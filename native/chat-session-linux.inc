// App-specific backend-only operations for Linux (WebKitGTK 4.1 + libsoup 3.0).
// No cookies or tokens cross the page bridge.

#include <sys/stat.h>

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <glib.h>
#include <libsoup/soup.h>
#include <webkit2/webkit2.h>

// Configure persistent SQLite cookie storage before any webview is created.
// Ephemeral contexts (such as isolated E2E runs) stay strictly in memory.
static void chat_configure_cookies(WebKitWebContext *ctx) {
  if (!ctx || webkit_web_context_is_ephemeral(ctx)) return;
  const std::string dir_id =
      !g_app_id.empty() ? g_app_id : "org.discourse.dev.chat.tinyjs.poc";
  gchar *dir = g_build_filename(g_get_user_data_dir(), dir_id.c_str(), "webkit",
                                nullptr);
  if (g_mkdir_with_parents(dir, 0700) == 0) {
    chmod(dir, 0700);
    gchar *cookie_path = g_build_filename(dir, "cookies.sqlite", nullptr);
    WebKitWebsiteDataManager *dm =
        webkit_web_context_get_website_data_manager(ctx);
    WebKitCookieManager *cm =
        dm ? webkit_website_data_manager_get_cookie_manager(dm) : nullptr;
    if (cm) {
      webkit_cookie_manager_set_persistent_storage(
          cm, cookie_path, WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
    }
    g_free(cookie_path);
  }
  g_free(dir);
}

static void do_chat_home() {
  if (g_wv) load_target_into(g_wv, g_target);
}

static void do_chat_reset_undo() {
  // WebKitGTK does not accumulate macOS NSUndoManager history.
}

static void do_chat_clear(const std::string &qid) {
  if (!g_wv) {
    send_got(qid, "{\"ok\":false}");
    return;
  }
  WebKitWebsiteDataManager *dm = webkit_web_view_get_website_data_manager(g_wv);
  if (!dm) {
    send_got(qid, "{\"ok\":false}");
    return;
  }
  auto *id = new std::string(qid);
  webkit_website_data_manager_clear(
      dm, WEBKIT_WEBSITE_DATA_ALL, 0, nullptr,
      +[](GObject *src, GAsyncResult *res, gpointer data) {
        std::unique_ptr<std::string> q(static_cast<std::string *>(data));
        GError *error = nullptr;
        gboolean ok = webkit_website_data_manager_clear_finish(
            WEBKIT_WEBSITE_DATA_MANAGER(src), res, &error);
        if (error) g_error_free(error);
        send_got(*q, ok ? "{\"ok\":true}" : "{\"ok\":false}");
      },
      id);
}

// --- Minimal strict JSON parser (C++17, zero external dependencies) ---------

namespace chat_json {

enum class Kind { JsonNull, JsonBool, JsonNumber, JsonString, JsonArray, JsonObject };

struct Value {
  Kind kind = Kind::JsonNull;
  bool bool_val = false;
  double num_val = 0.0;
  std::string str_val;
  std::vector<Value> arr_val;
  std::map<std::string, Value> obj_val;
};

class Parser {
 public:
  explicit Parser(const std::string &input) : s_(input) {}

  std::optional<Value> parse() {
    skip_ws();
    auto v = parse_value(0);
    if (!v) return std::nullopt;
    skip_ws();
    if (pos_ != s_.size()) return std::nullopt;
    return v;
  }

 private:
  static constexpr int kMaxDepth = 32;
  const std::string &s_;
  size_t pos_ = 0;

  void skip_ws() {
    while (pos_ < s_.size()) {
      unsigned char c = static_cast<unsigned char>(s_[pos_]);
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n') pos_++;
      else break;
    }
  }

  static void append_utf8(std::string &out, uint32_t cp) {
    if (cp <= 0x7F) {
      out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
      out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
      out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
      out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  }

  std::optional<uint16_t> parse_hex4() {
    if (pos_ + 4 > s_.size()) return std::nullopt;
    uint16_t val = 0;
    for (int i = 0; i < 4; i++) {
      char c = s_[pos_++];
      val <<= 4;
      if (c >= '0' && c <= '9') val |= static_cast<uint16_t>(c - '0');
      else if (c >= 'a' && c <= 'f') val |= static_cast<uint16_t>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') val |= static_cast<uint16_t>(c - 'A' + 10);
      else return std::nullopt;
    }
    return val;
  }

  std::optional<std::string> parse_string() {
    if (pos_ >= s_.size() || s_[pos_] != '"') return std::nullopt;
    pos_++;
    std::string out;
    while (pos_ < s_.size()) {
      unsigned char c = static_cast<unsigned char>(s_[pos_++]);
      if (c == '"') return out;
      if (c < 0x20) return std::nullopt;
      if (c != '\\') {
        out.push_back(static_cast<char>(c));
        continue;
      }
      if (pos_ >= s_.size()) return std::nullopt;
      char esc = s_[pos_++];
      switch (esc) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
          auto u1 = parse_hex4();
          if (!u1) return std::nullopt;
          uint32_t cp = *u1;
          if (cp >= 0xD800 && cp <= 0xDBFF) {
            if (pos_ + 2 > s_.size() || s_[pos_] != '\\' || s_[pos_ + 1] != 'u') {
              return std::nullopt;
            }
            pos_ += 2;
            auto u2 = parse_hex4();
            if (!u2 || *u2 < 0xDC00 || *u2 > 0xDFFF) return std::nullopt;
            cp = 0x10000 + (((cp - 0xD800) << 10) | (*u2 - 0xDC00));
          } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            return std::nullopt;
          }
          append_utf8(out, cp);
          break;
        }
        default:
          return std::nullopt;
      }
    }
    return std::nullopt;
  }

  std::optional<Value> parse_number() {
    size_t start = pos_;
    if (pos_ < s_.size() && s_[pos_] == '-') pos_++;
    if (pos_ >= s_.size()) return std::nullopt;
    if (s_[pos_] == '0') {
      pos_++;
    } else if (s_[pos_] >= '1' && s_[pos_] <= '9') {
      while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') pos_++;
    } else {
      return std::nullopt;
    }
    if (pos_ < s_.size() && s_[pos_] == '.') {
      pos_++;
      if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') return std::nullopt;
      while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') pos_++;
    }
    if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
      pos_++;
      if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) pos_++;
      if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') return std::nullopt;
      while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') pos_++;
    }
    std::string token = s_.substr(start, pos_ - start);
    char *end = nullptr;
    double num = std::strtod(token.c_str(), &end);
    if (!end || static_cast<size_t>(end - token.c_str()) != token.size()) {
      return std::nullopt;
    }
    Value v;
    v.kind = Kind::JsonNumber;
    v.num_val = num;
    return v;
  }

  bool match_literal(const char *lit) {
    size_t len = std::strlen(lit);
    if (pos_ + len > s_.size() || s_.compare(pos_, len, lit) != 0) return false;
    pos_ += len;
    return true;
  }

  std::optional<Value> parse_value(int depth) {
    if (depth > kMaxDepth || pos_ >= s_.size()) return std::nullopt;
    char c = s_[pos_];
    if (c == 'n') {
      if (!match_literal("null")) return std::nullopt;
      return Value{};
    }
    if (c == 't') {
      if (!match_literal("true")) return std::nullopt;
      Value v;
      v.kind = Kind::JsonBool;
      v.bool_val = true;
      return v;
    }
    if (c == 'f') {
      if (!match_literal("false")) return std::nullopt;
      Value v;
      v.kind = Kind::JsonBool;
      v.bool_val = false;
      return v;
    }
    if (c == '"') {
      auto str = parse_string();
      if (!str) return std::nullopt;
      Value v;
      v.kind = Kind::JsonString;
      v.str_val = std::move(*str);
      return v;
    }
    if (c == '[') {
      pos_++;
      Value v;
      v.kind = Kind::JsonArray;
      skip_ws();
      if (pos_ < s_.size() && s_[pos_] == ']') {
        pos_++;
        return v;
      }
      for (;;) {
        auto item = parse_value(depth + 1);
        if (!item) return std::nullopt;
        v.arr_val.push_back(std::move(*item));
        skip_ws();
        if (pos_ >= s_.size()) return std::nullopt;
        if (s_[pos_] == ']') {
          pos_++;
          return v;
        }
        if (s_[pos_] != ',') return std::nullopt;
        pos_++;
        skip_ws();
      }
    }
    if (c == '{') {
      pos_++;
      Value v;
      v.kind = Kind::JsonObject;
      skip_ws();
      if (pos_ < s_.size() && s_[pos_] == '}') {
        pos_++;
        return v;
      }
      for (;;) {
        auto key = parse_string();
        if (!key) return std::nullopt;
        skip_ws();
        if (pos_ >= s_.size() || s_[pos_] != ':') return std::nullopt;
        pos_++;
        skip_ws();
        auto val = parse_value(depth + 1);
        if (!val) return std::nullopt;
        v.obj_val[std::move(*key)] = std::move(*val);
        skip_ws();
        if (pos_ >= s_.size()) return std::nullopt;
        if (s_[pos_] == '}') {
          pos_++;
          return v;
        }
        if (s_[pos_] != ',') return std::nullopt;
        pos_++;
        skip_ws();
      }
    }
    if (c == '-' || (c >= '0' && c <= '9')) return parse_number();
    return std::nullopt;
  }
};

}  // namespace chat_json

static std::optional<std::string> chat_json_get_nonempty_string(
    const std::string &body, const char *key) {
  auto root = chat_json::Parser(body).parse();
  if (!root || root->kind != chat_json::Kind::JsonObject) return std::nullopt;
  auto it = root->obj_val.find(key);
  if (it == root->obj_val.end() || it->second.kind != chat_json::Kind::JsonString ||
      it->second.str_val.empty()) {
    return std::nullopt;
  }
  return it->second.str_val;
}

static bool chat_json_has_string(const std::string &body, const char *key) {
  auto root = chat_json::Parser(body).parse();
  if (!root || root->kind != chat_json::Kind::JsonObject) return false;
  auto it = root->obj_val.find(key);
  return it != root->obj_val.end() && it->second.kind == chat_json::Kind::JsonString;
}

static bool chat_json_has_current_user_id(const std::string &body) {
  auto root = chat_json::Parser(body).parse();
  if (!root || root->kind != chat_json::Kind::JsonObject) return false;
  auto user = root->obj_val.find("current_user");
  if (user == root->obj_val.end() || user->second.kind != chat_json::Kind::JsonObject) {
    return false;
  }
  auto id = user->second.obj_val.find("id");
  return id != user->second.obj_val.end() &&
         id->second.kind == chat_json::Kind::JsonNumber;
}

// --- Origin validation and cookie domain matching ---------------------------

static std::string chat_ascii_lower(std::string s) {
  for (char &c : s) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return s;
}

static int chat_effective_https_port(int port) {
  return (port == -1 || port == 443) ? 443 : port;
}

static bool chat_cookie_matches(SoupCookie *cookie, const std::string &host) {
  if (!cookie || host.empty()) return false;
  const char *raw_domain = soup_cookie_get_domain(cookie);
  if (!raw_domain || !*raw_domain) return false;
  std::string domain = chat_ascii_lower(raw_domain);
  std::string lower_host = chat_ascii_lower(host);
  bool has_dot = !domain.empty() && domain[0] == '.';
  std::string bare = has_dot ? domain.substr(1) : domain;
  if (bare.empty()) return false;
  if (lower_host == bare) return true;
  if (has_dot && lower_host.size() > domain.size() &&
      lower_host.compare(lower_host.size() - domain.size(), domain.size(),
                         domain) == 0) {
    return true;
  }
  return false;
}

static bool chat_is_hex_token(const std::string &token) {
  if (token.size() != 32) return false;
  for (char c : token) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
          (c >= 'A' && c <= 'F'))) {
      return false;
    }
  }
  return true;
}

static bool chat_validate_session_args(const std::string &origin,
                                       const std::string &token,
                                       const std::string &operation) {
  if (operation != "check" && operation != "logout") return false;
  if (operation == "logout" && !token.empty()) return false;
  if (!token.empty() && !chat_is_hex_token(token)) return false;
  GUri *uri = g_uri_parse(origin.c_str(), G_URI_FLAGS_NONE, nullptr);
  if (!uri) return false;
  const char *scheme = g_uri_get_scheme(uri);
  const char *host = g_uri_get_host(uri);
  const char *userinfo = g_uri_get_userinfo(uri);
  const char *query = g_uri_get_query(uri);
  const char *fragment = g_uri_get_fragment(uri);
  const char *path = g_uri_get_path(uri);
  bool ok = scheme && g_ascii_strcasecmp(scheme, "https") == 0 && host &&
            *host && !userinfo && !query && !fragment &&
            (!path || !*path || std::strcmp(path, "/") == 0);
  g_uri_unref(uri);
  return ok;
}

// --- Testable cookie store & HTTP request abstraction -----------------------

struct ChatCookieBackend {
  virtual ~ChatCookieBackend() = default;
  // Transfers ownership of every SoupCookie* in the vector to the callback.
  virtual void get_cookies(
      const std::string &origin,
      std::function<void(std::vector<SoupCookie *>)> cb) = 0;
  // Implementations must copy cookie if retained beyond this call.
  virtual void add_cookie(SoupCookie *cookie, std::function<void()> cb) = 0;
  // Implementations must copy cookie if retained beyond this call.
  virtual void delete_cookie(SoupCookie *cookie, std::function<void()> cb) = 0;
};

struct WebKitCookieBackend : ChatCookieBackend {
  explicit WebKitCookieBackend(WebKitCookieManager *manager) : cm_(manager) {
    if (cm_) g_object_ref(cm_);
  }
  ~WebKitCookieBackend() override {
    if (cm_) g_object_unref(cm_);
  }

  void get_cookies(
      const std::string &origin,
      std::function<void(std::vector<SoupCookie *>)> cb) override {
    if (!cm_) {
      cb({});
      return;
    }
    auto *ctx = new std::function<void(std::vector<SoupCookie *>)>(std::move(cb));
#if WEBKIT_CHECK_VERSION(2, 42, 0)
    (void)origin;
    webkit_cookie_manager_get_all_cookies(
        cm_, nullptr,
        +[](GObject *src, GAsyncResult *res, gpointer data) {
          std::unique_ptr<std::function<void(std::vector<SoupCookie *>)>> done(
              static_cast<std::function<void(std::vector<SoupCookie *>)> *>(data));
          GError *error = nullptr;
          GList *list = webkit_cookie_manager_get_all_cookies_finish(
              WEBKIT_COOKIE_MANAGER(src), res, &error);
          if (error) g_error_free(error);
          std::vector<SoupCookie *> cookies;
          for (GList *l = list; l; l = l->next) {
            cookies.push_back(static_cast<SoupCookie *>(l->data));
          }
          g_list_free(list);
          (*done)(std::move(cookies));
        },
        ctx);
#else
    std::string uri = origin + "/";
    webkit_cookie_manager_get_cookies(
        cm_, uri.c_str(), nullptr,
        +[](GObject *src, GAsyncResult *res, gpointer data) {
          std::unique_ptr<std::function<void(std::vector<SoupCookie *>)>> done(
              static_cast<std::function<void(std::vector<SoupCookie *>)> *>(data));
          GError *error = nullptr;
          GList *list = webkit_cookie_manager_get_cookies_finish(
              WEBKIT_COOKIE_MANAGER(src), res, &error);
          if (error) g_error_free(error);
          std::vector<SoupCookie *> cookies;
          for (GList *l = list; l; l = l->next) {
            cookies.push_back(static_cast<SoupCookie *>(l->data));
          }
          g_list_free(list);
          (*done)(std::move(cookies));
        },
        ctx);
#endif
  }

  void add_cookie(SoupCookie *cookie, std::function<void()> cb) override {
    if (!cm_ || !cookie) {
      cb();
      return;
    }
    struct AddCtx {
      SoupCookie *cookie;
      std::function<void()> cb;
    };
    auto *ctx = new AddCtx{soup_cookie_copy(cookie), std::move(cb)};
    webkit_cookie_manager_add_cookie(
        cm_, ctx->cookie, nullptr,
        +[](GObject *src, GAsyncResult *res, gpointer data) {
          std::unique_ptr<AddCtx> c(static_cast<AddCtx *>(data));
          GError *error = nullptr;
          webkit_cookie_manager_add_cookie_finish(WEBKIT_COOKIE_MANAGER(src),
                                                  res, &error);
          if (error) g_error_free(error);
          soup_cookie_free(c->cookie);
          c->cb();
        },
        ctx);
  }

  void delete_cookie(SoupCookie *cookie, std::function<void()> cb) override {
    if (!cm_ || !cookie) {
      cb();
      return;
    }
    struct DelCtx {
      SoupCookie *cookie;
      std::function<void()> cb;
    };
    auto *ctx = new DelCtx{soup_cookie_copy(cookie), std::move(cb)};
    webkit_cookie_manager_delete_cookie(
        cm_, ctx->cookie, nullptr,
        +[](GObject *src, GAsyncResult *res, gpointer data) {
          std::unique_ptr<DelCtx> c(static_cast<DelCtx *>(data));
          GError *error = nullptr;
          webkit_cookie_manager_delete_cookie_finish(
              WEBKIT_COOKIE_MANAGER(src), res, &error);
          if (error) g_error_free(error);
          soup_cookie_free(c->cookie);
          c->cb();
        },
        ctx);
  }

 private:
  WebKitCookieManager *cm_ = nullptr;
};

struct ChatSessionResponse {
  bool network_error = false;
  unsigned int status = 0;
  std::string location;
  std::string body;
  std::string request_url;
};

class ChatSessionRequest
    : public std::enable_shared_from_this<ChatSessionRequest> {
 public:
  std::string qid;
  std::string origin;
  std::string token;
  std::string operation;
  std::shared_ptr<ChatCookieBackend> store;
  SoupSession *session = nullptr;
  SoupCookieJar *jar = nullptr;
  GCancellable *cancellable = nullptr;
  guint timeout_id = 0;
  bool finished = false;

  ChatSessionRequest() {
    session = soup_session_new();
    soup_session_set_timeout(session, 12);
    jar = soup_cookie_jar_new();
    soup_cookie_jar_set_accept_policy(jar, SOUP_COOKIE_JAR_ACCEPT_ALWAYS);
    soup_session_add_feature(session, SOUP_SESSION_FEATURE(jar));
    cancellable = g_cancellable_new();
  }

  virtual ~ChatSessionRequest() {
    if (timeout_id) {
      g_source_remove(timeout_id);
      timeout_id = 0;
    }
    if (cancellable) {
      g_cancellable_cancel(cancellable);
    }
    if (session) {
      soup_session_abort(session);
      g_object_unref(session);
      session = nullptr;
    }
    if (jar) {
      g_object_unref(jar);
      jar = nullptr;
    }
    if (cancellable) {
      g_object_unref(cancellable);
      cancellable = nullptr;
    }
  }

  void start() {
    if (!chat_validate_session_args(origin, token, operation)) {
      finish("unavailable");
      return;
    }
    if (!origin.empty() && origin.back() == '/') origin.pop_back();
    if (!store) {
      finish("unavailable");
      return;
    }
    auto *weak = new std::weak_ptr<ChatSessionRequest>(weak_from_this());
    timeout_id = g_timeout_add_seconds_full(
        G_PRIORITY_DEFAULT, 20,
        +[](gpointer data) -> gboolean {
          auto *w = static_cast<std::weak_ptr<ChatSessionRequest> *>(data);
          if (auto self = w->lock()) {
            self->timeout_id = 0;
            self->finish("unavailable");
          }
          return G_SOURCE_REMOVE;
        },
        weak,
        +[](gpointer data) {
          delete static_cast<std::weak_ptr<ChatSessionRequest> *>(data);
        });

    auto self = shared_from_this();
    store->get_cookies(origin, [self](std::vector<SoupCookie *> cookies) {
      if (self->finished) {
        for (SoupCookie *c : cookies) soup_cookie_free(c);
        return;
      }
      GUri *origin_uri =
          g_uri_parse(self->origin.c_str(), G_URI_FLAGS_NONE, nullptr);
      const char *raw_host = origin_uri ? g_uri_get_host(origin_uri) : nullptr;
      std::string host = raw_host ? chat_ascii_lower(raw_host) : "";
      for (SoupCookie *c : cookies) {
        if (origin_uri && chat_cookie_matches(c, host)) {
          soup_cookie_jar_add_cookie_full(self->jar, soup_cookie_copy(c),
                                          origin_uri, origin_uri);
        }
        soup_cookie_free(c);
      }
      if (origin_uri) g_uri_unref(origin_uri);

      if (self->token.empty()) {
        self->check();
        return;
      }
      self->request("/session/csrf.json", "GET", "",
                    [self](ChatSessionResponse resp) {
                      auto csrf = (!resp.network_error && resp.status == 200)
                                      ? chat_json_get_nonempty_string(resp.body,
                                                                      "csrf")
                                      : std::nullopt;
                      if (!csrf) {
                        self->finish("unavailable");
                        return;
                      }
                      std::string path = "/session/otp/" + self->token;
                      self->request(
                          path, "POST", *csrf,
                          [self](ChatSessionResponse otp) {
                            if (otp.network_error || otp.status != 302 ||
                                otp.location.empty() ||
                                !self->is_valid_otp_redirect(otp)) {
                              self->finish("expired");
                              return;
                            }
                            self->check();
                          });
                    });
    });
  }

 protected:
  virtual void on_finish(const std::string &status) {
    send_got(qid, "{\"status\":" + json_escape(status) + "}");
  }

  virtual void finish(const std::string &status) {
    if (finished) return;
    finished = true;
    if (timeout_id) {
      g_source_remove(timeout_id);
      timeout_id = 0;
    }
    if (cancellable) g_cancellable_cancel(cancellable);
    if (session) soup_session_abort(session);
    on_finish(status);
  }

  virtual void request(const std::string &path, const std::string &method,
                       const std::string &csrf,
                       std::function<void(ChatSessionResponse)> cb) {
    std::string url = origin + path;
    SoupMessage *msg = soup_message_new(method.c_str(), url.c_str());
    if (!msg) {
      ChatSessionResponse resp;
      resp.network_error = true;
      resp.request_url = url;
      cb(std::move(resp));
      return;
    }
    // Never forward cookies or the OTP through redirects, even to the same origin.
    soup_message_set_flags(msg, SOUP_MESSAGE_NO_REDIRECT);
    SoupMessageHeaders *headers = soup_message_get_request_headers(msg);
    soup_message_headers_replace(headers, "Accept", "application/json");
    soup_message_headers_replace(headers, "X-Requested-With", "XMLHttpRequest");
    if (!csrf.empty()) {
      soup_message_headers_replace(headers, "X-CSRF-Token", csrf.c_str());
    }
    if (method == "POST") {
      GBytes *empty = g_bytes_new_static("", 0);
      soup_message_set_request_body_from_bytes(msg, nullptr, empty);
      g_bytes_unref(empty);
    }

    struct ReqCtx {
      std::shared_ptr<ChatSessionRequest> self;
      SoupMessage *msg;
      std::string url;
      std::function<void(ChatSessionResponse)> cb;
    };
    auto *ctx = new ReqCtx{shared_from_this(), msg, url, std::move(cb)};
    soup_session_send_and_read_async(
        session, msg, G_PRIORITY_DEFAULT, cancellable,
        +[](GObject *src, GAsyncResult *res, gpointer data) {
          std::unique_ptr<ReqCtx> c(static_cast<ReqCtx *>(data));
          GError *error = nullptr;
          GBytes *bytes = soup_session_send_and_read_finish(
              SOUP_SESSION(src), res, &error);
          ChatSessionResponse resp;
          resp.request_url = c->url;
          if (error) {
            resp.network_error = true;
            g_error_free(error);
          } else {
            resp.status = soup_message_get_status(c->msg);
            SoupMessageHeaders *rh = soup_message_get_response_headers(c->msg);
            if (rh) {
              const char *loc = soup_message_headers_get_one(rh, "Location");
              if (loc) resp.location = loc;
            }
            if (bytes) {
              gsize len = 0;
              const char *raw =
                  static_cast<const char *>(g_bytes_get_data(bytes, &len));
              if (raw && len) resp.body.assign(raw, len);
            }
          }
          if (bytes) g_bytes_unref(bytes);
          g_object_unref(c->msg);
          if (!c->self->finished) c->cb(std::move(resp));
        },
        ctx);
  }

  std::string origin_host() const {
    GUri *uri = g_uri_parse(origin.c_str(), G_URI_FLAGS_NONE, nullptr);
    if (!uri) return "";
    const char *h = g_uri_get_host(uri);
    std::string host = h ? chat_ascii_lower(h) : "";
    g_uri_unref(uri);
    return host;
  }

  bool is_valid_otp_redirect(const ChatSessionResponse &otp) const {
    GUri *origin_uri = g_uri_parse(origin.c_str(), G_URI_FLAGS_NONE, nullptr);
    if (!origin_uri) return false;
    GUri *base = g_uri_parse(otp.request_url.c_str(), G_URI_FLAGS_NONE, nullptr);
    GUri *loc =
        base ? g_uri_parse_relative(base, otp.location.c_str(),
                                    G_URI_FLAGS_NONE, nullptr)
             : g_uri_parse(otp.location.c_str(), G_URI_FLAGS_NONE, nullptr);
    if (base) g_uri_unref(base);
    bool ok = false;
    if (loc) {
      const char *scheme = g_uri_get_scheme(loc);
      const char *loc_host = g_uri_get_host(loc);
      const char *orig_host = g_uri_get_host(origin_uri);
      const char *path = g_uri_get_path(loc);
      const char *userinfo = g_uri_get_userinfo(loc);
      ok = scheme && g_ascii_strcasecmp(scheme, "https") == 0 && loc_host &&
           orig_host &&
           chat_ascii_lower(loc_host) == chat_ascii_lower(orig_host) &&
           chat_effective_https_port(g_uri_get_port(loc)) ==
               chat_effective_https_port(g_uri_get_port(origin_uri)) &&
           !userinfo && path && std::strcmp(path, "/") == 0;
      g_uri_unref(loc);
    }
    g_uri_unref(origin_uri);
    return ok;
  }

  void clear_site_cookies() {
    auto self = shared_from_this();
    store->get_cookies(origin, [self](std::vector<SoupCookie *> cookies) {
      if (self->finished) {
        for (SoupCookie *c : cookies) soup_cookie_free(c);
        return;
      }
      std::string host = self->origin_host();
      std::vector<SoupCookie *> matching;
      for (SoupCookie *c : cookies) {
        if (chat_cookie_matches(c, host)) matching.push_back(c);
        else soup_cookie_free(c);
      }
      if (matching.empty()) {
        self->finish("logged-out");
        return;
      }
      auto remaining = std::make_shared<size_t>(matching.size());
      for (SoupCookie *c : matching) {
        self->store->delete_cookie(c, [self, remaining]() {
          if (--(*remaining) == 0 && !self->finished) {
            self->finish("logged-out");
          }
        });
        soup_cookie_free(c);
      }
    });
  }

  void logout() {
    auto self = shared_from_this();
    request("/session/csrf.json", "GET", "",
            [self](ChatSessionResponse resp) {
              auto csrf = (!resp.network_error && resp.status == 200)
                              ? chat_json_get_nonempty_string(resp.body, "csrf")
                              : std::nullopt;
              if (!csrf) {
                self->finish("unavailable");
                return;
              }
              self->request(
                  "/session/current.json", "DELETE", *csrf,
                  [self](ChatSessionResponse del) {
                    if (del.network_error || del.status != 200 ||
                        !chat_json_has_string(del.body, "redirect_url")) {
                      self->finish("unavailable");
                      return;
                    }
                    self->clear_site_cookies();
                  });
            });
  }

  void check() {
    auto self = shared_from_this();
    request("/session/current.json", "GET", "",
            [self](ChatSessionResponse resp) {
              if (resp.network_error) {
                self->finish("unavailable");
                return;
              }
              if (resp.status == 401 || resp.status == 403 ||
                  resp.status == 404) {
                if (self->operation == "logout") self->clear_site_cookies();
                else self->finish("expired");
                return;
              }
              if (resp.status != 200 ||
                  !chat_json_has_current_user_id(resp.body)) {
                self->finish("unavailable");
                return;
              }
              if (self->operation == "logout") {
                self->logout();
                return;
              }
              // Session rotation and login cookies must reach WebKit before chat navigates.
              std::string host = self->origin_host();
              GSList *all = soup_cookie_jar_all_cookies(self->jar);
              std::vector<SoupCookie *> matching;
              for (GSList *l = all; l; l = l->next) {
                auto *c = static_cast<SoupCookie *>(l->data);
                if (chat_cookie_matches(c, host)) matching.push_back(c);
                else soup_cookie_free(c);
              }
              g_slist_free(all);
              if (matching.empty()) {
                self->finish("active");
                return;
              }
              auto remaining = std::make_shared<size_t>(matching.size());
              for (SoupCookie *c : matching) {
                self->store->add_cookie(c, [self, remaining]() {
                  if (--(*remaining) == 0 && !self->finished) {
                    self->finish("active");
                  }
                });
                soup_cookie_free(c);
              }
            });
  }
};

static void do_chat_session(const std::string &qid, const std::string &origin,
                            const std::string &token,
                            const std::string &operation) {
  auto req = std::make_shared<ChatSessionRequest>();
  req->qid = qid;
  req->origin = origin;
  req->token = token;
  req->operation = operation;
  if (!g_wv) {
    send_got(qid, "{\"status\":\"unavailable\"}");
    return;
  }
  WebKitWebsiteDataManager *dm = webkit_web_view_get_website_data_manager(g_wv);
  WebKitCookieManager *cm =
      dm ? webkit_website_data_manager_get_cookie_manager(dm) : nullptr;
  req->store = std::make_shared<WebKitCookieBackend>(cm);
  req->start();
}
