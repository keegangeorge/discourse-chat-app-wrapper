#include <cassert>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <glib.h>
#include <libsoup/soup.h>
#include <webkit2/webkit2.h>

// Minimal launcher stubs required by native/chat-session-linux.inc.
static std::string g_app_id = "org.discourse.dev.chat.tinyjs.poc";
static std::string g_target = "index.html";
static WebKitWebView *g_wv = nullptr;
static void load_target_into(WebKitWebView *, const std::string &) {}
static std::string json_escape(const std::string &in) {
  std::string out = "\"";
  for (char c : in) {
    if (c == '"' || c == '\\') out.push_back('\\');
    out.push_back(c);
  }
  out.push_back('"');
  return out;
}
static void send_got(const std::string &, const std::string &) {}

#include "../native/chat-session-linux.inc"

struct MockCookieStore : ChatCookieBackend {
  std::vector<SoupCookie *> initial;
  std::vector<SoupCookie *> saved;
  std::vector<SoupCookie *> deleted;

  ~MockCookieStore() override {
    for (SoupCookie *c : initial) soup_cookie_free(c);
    for (SoupCookie *c : saved) soup_cookie_free(c);
    for (SoupCookie *c : deleted) soup_cookie_free(c);
  }

  void seed(const char *name, const char *value, const char *domain) {
    SoupCookie *c = soup_cookie_new(name, value, domain, "/", -1);
    soup_cookie_set_secure(c, TRUE);
    initial.push_back(c);
  }

  void get_cookies(
      const std::string &,
      std::function<void(std::vector<SoupCookie *>)> cb) override {
    std::vector<SoupCookie *> out;
    out.reserve(initial.size());
    for (SoupCookie *c : initial) out.push_back(soup_cookie_copy(c));
    cb(std::move(out));
  }

  void add_cookie(SoupCookie *cookie, std::function<void()> cb) override {
    saved.push_back(soup_cookie_copy(cookie));
    cb();
  }

  void delete_cookie(SoupCookie *cookie, std::function<void()> cb) override {
    deleted.push_back(soup_cookie_copy(cookie));
    cb();
  }
};

class MockSession : public ChatSessionRequest {
 public:
  std::string outcome;
  std::string scenario;
  std::vector<std::string> paths;

 protected:
  void on_finish(const std::string &status) override { outcome = status; }

  void request(const std::string &path, const std::string &method,
               const std::string &csrf,
               std::function<void(ChatSessionResponse)> cb) override {
    paths.push_back(path);

    // Only the selected site's cookies may enter the ephemeral network jar.
    GSList *all = soup_cookie_jar_all_cookies(jar);
    for (GSList *l = all; l; l = l->next) {
      auto *c = static_cast<SoupCookie *>(l->data);
      const char *dom = soup_cookie_get_domain(c);
      assert(dom && std::strstr(dom, "unrelated") == nullptr);
      assert(dom && std::strstr(dom, "evilcommunity") == nullptr);
    }
    g_slist_free_full(all, reinterpret_cast<GDestroyNotify>(soup_cookie_free));

    ChatSessionResponse resp;
    resp.request_url = origin + path;
    resp.status = 200;
    resp.body = "{}";

    if (method == "DELETE") {
      assert(path == "/session/current.json");
      assert(csrf == "csrf-token");
      resp.status = (scenario == "logout-failed") ? 500 : 200;
      resp.body = "{\"redirect_url\":\"/\"}";
    } else if (path == "/session/csrf.json") {
      assert(method == "GET");
      resp.body =
          (scenario == "bad-csrf") ? "{}" : "{\"csrf\":\"csrf-token\"}";
    } else if (path.rfind("/session/otp/", 0) == 0) {
      assert(method == "POST");
      assert(csrf == "csrf-token");
      resp.status = 302;
      if (scenario == "redirect") {
        resp.location = "https://unrelated.test/";
      } else if (scenario == "missing-redirect") {
        resp.location = "";
      } else if (scenario == "non-root-redirect") {
        resp.location = "https://community.test/login";
      } else if (scenario == "wrong-port-redirect") {
        resp.location = "https://community.test:8443/";
      } else {
        resp.location = "https://community.test/";
      }
      SoupCookie *rotated =
          soup_cookie_new("_t", "new-session", "community.test", "/", -1);
      soup_cookie_set_secure(rotated, TRUE);
      GUri *uri = g_uri_parse(resp.request_url.c_str(), G_URI_FLAGS_NONE, nullptr);
      soup_cookie_jar_add_cookie_full(jar, rotated, uri, uri);
      g_uri_unref(uri);
    } else {
      assert(path == "/session/current.json");
      if (scenario == "expired" || scenario == "logout-expired") {
        resp.status = 403;
      } else if (scenario == "expired-404" ||
                 scenario == "logout-expired-404") {
        resp.status = 404;
      }
      resp.body = (scenario == "invalid-json")
                      ? "{}"
                      : "{\"current_user\":{\"id\":42}}";
    }

    cb(std::move(resp));
  }
};

static void test_json_parser() {
  assert(chat_json_get_nonempty_string("{\"csrf\":\"abc\\n123\"}", "csrf") ==
         std::optional<std::string>("abc\n123"));
  assert(!chat_json_get_nonempty_string("{\"csrf\":\"\"}", "csrf"));
  assert(!chat_json_get_nonempty_string("{\"csrf\":123}", "csrf"));
  assert(!chat_json_get_nonempty_string("{\"csrf\":\"ok\"} trailing", "csrf"));
  assert(chat_json_has_string("{\"redirect_url\":\"/\"}", "redirect_url"));
  assert(chat_json_has_string("{\"redirect_url\":\"\"}", "redirect_url"));
  assert(!chat_json_has_string("{\"redirect_url\":null}", "redirect_url"));
  assert(chat_json_has_current_user_id("{\"current_user\":{\"id\":42}}"));
  assert(!chat_json_has_current_user_id("{\"current_user\":{\"id\":\"42\"}}"));
  assert(!chat_json_has_current_user_id("{\"current_user\":{\"id\":null}}"));
  assert(!chat_json_has_current_user_id("{\"current_user\":{\"id\":true}}"));
  assert(chat_json_get_nonempty_string("{\"csrf\":\"\\u0041\\u0042\"}", "csrf") ==
         std::optional<std::string>("AB"));

  // Deeply nested input must fail cleanly without overflowing the stack.
  std::string deep(100, '[');
  deep += std::string(100, ']');
  assert(!chat_json::Parser(deep).parse());
}

static void test_validation_and_cookie_matching() {
  const std::string tok(32, 'a');
  assert(chat_validate_session_args("https://community.test", "", "check"));
  assert(chat_validate_session_args("https://community.test/", tok, "check"));
  assert(chat_validate_session_args("https://community.test", "", "logout"));
  assert(!chat_validate_session_args("http://community.test", "", "check"));
  assert(!chat_validate_session_args("https://user@community.test", "", "check"));
  assert(!chat_validate_session_args("https://community.test?a=1", "", "check"));
  assert(!chat_validate_session_args("https://community.test#frag", "", "check"));
  assert(!chat_validate_session_args("https://community.test/chat", "", "check"));
  assert(!chat_validate_session_args("https://community.test", tok, "logout"));
  assert(!chat_validate_session_args("https://community.test", "short", "check"));
  assert(!chat_validate_session_args("https://community.test",
                                     std::string(32, 'g'), "check"));
  assert(!chat_validate_session_args("https://community.test", "", "delete"));

  SoupCookie *host_only = soup_cookie_new("a", "1", "community.test", "/", -1);
  SoupCookie *dotted = soup_cookie_new("b", "2", ".community.test", "/", -1);
  SoupCookie *evil = soup_cookie_new("c", "3", "evilcommunity.test", "/", -1);
  SoupCookie *other = soup_cookie_new("d", "4", "unrelated.test", "/", -1);
  assert(chat_cookie_matches(host_only, "community.test"));
  assert(!chat_cookie_matches(host_only, "sub.community.test"));
  assert(chat_cookie_matches(dotted, "community.test"));
  assert(chat_cookie_matches(dotted, "sub.community.test"));
  assert(!chat_cookie_matches(evil, "community.test"));
  assert(!chat_cookie_matches(other, "community.test"));
  soup_cookie_free(host_only);
  soup_cookie_free(dotted);
  soup_cookie_free(evil);
  soup_cookie_free(other);
}

static void test_scenarios() {
  const std::vector<std::string> scenarios = {
      "active",
      "expired",
      "expired-404",
      "logout-expired-404",
      "invalid-json",
      "login",
      "bad-csrf",
      "redirect",
      "missing-redirect",
      "non-root-redirect",
      "wrong-port-redirect",
      "logout",
      "logout-expired",
      "logout-failed",
  };
  for (const auto &scenario : scenarios) {
    auto req = std::make_shared<MockSession>();
    auto store = std::make_shared<MockCookieStore>();
    store->seed("secret", "unrelated", "unrelated.test");
    store->seed("trick", "evil", "evilcommunity.test");
    store->seed("_t", "existing-session", "community.test");
    store->seed("_forum_session", "dot-session", ".community.test");

    req->operation = (scenario.rfind("logout", 0) == 0) ? "logout" : "check";
    req->store = store;
    req->origin = "https://community.test";
    req->scenario = scenario;
    if (scenario == "login" || scenario == "bad-csrf" ||
        scenario == "redirect" || scenario == "missing-redirect" ||
        scenario == "non-root-redirect" || scenario == "wrong-port-redirect") {
      req->token = std::string(32, 'a');
    }
    req->start();

    std::string expected = "unavailable";
    if (scenario == "active" || scenario == "login") {
      expected = "active";
    } else if (scenario == "expired" || scenario == "expired-404" ||
               scenario == "redirect" || scenario == "missing-redirect" ||
               scenario == "non-root-redirect" ||
               scenario == "wrong-port-redirect") {
      expected = "expired";
    } else if (scenario == "logout" || scenario == "logout-expired" ||
               scenario == "logout-expired-404") {
      expected = "logged-out";
    }
    assert(req->outcome == expected);

    if (expected == "logged-out") {
      assert(store->deleted.size() == 2);
      for (SoupCookie *c : store->deleted) {
        const char *dom = soup_cookie_get_domain(c);
        assert(dom && (std::strcmp(dom, "community.test") == 0 ||
                       std::strcmp(dom, ".community.test") == 0));
      }
    } else {
      assert(store->deleted.empty());
    }

    if (scenario == "login") {
      assert(req->paths.size() == 3);
      bool found_new = false;
      for (SoupCookie *c : store->saved) {
        if (std::strcmp(soup_cookie_get_name(c), "_t") == 0 &&
            std::strcmp(soup_cookie_get_value(c), "new-session") == 0) {
          found_new = true;
        }
      }
      assert(found_new);
    }
    if (scenario == "bad-csrf") assert(req->paths.size() == 1);
    if (scenario == "redirect" || scenario == "missing-redirect" ||
        scenario == "non-root-redirect" || scenario == "wrong-port-redirect") {
      assert(req->paths.size() == 2);
      assert(store->saved.empty());
    }
  }
}

struct LoopbackState {
  int target_hits = 0;
  bool done = false;
  unsigned int status = 0;
  std::string location;
  std::string cookie_value;
};

static void test_libsoup_no_redirect_and_cookie_capture() {
  GError *error = nullptr;
  SoupServer *server = soup_server_new(nullptr, nullptr);
  assert(server != nullptr);
  LoopbackState state;

  soup_server_add_handler(
      server, nullptr,
      +[](SoupServer *, SoupServerMessage *msg, const char *path, GHashTable *,
          gpointer data) {
        auto *st = static_cast<LoopbackState *>(data);
        if (std::strcmp(path, "/redirect") == 0) {
          soup_server_message_set_status(msg, SOUP_STATUS_FOUND, nullptr);
          SoupMessageHeaders *rh = soup_server_message_get_response_headers(msg);
          soup_message_headers_append(rh, "Location", "/target");
          soup_message_headers_append(
              rh, "Set-Cookie", "_t=loopback-token; Path=/; HttpOnly");
        } else {
          st->target_hits++;
          soup_server_message_set_status(msg, SOUP_STATUS_OK, nullptr);
        }
      },
      &state, nullptr);

  gboolean listening = soup_server_listen_local(
      server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, &error);
  assert(listening && !error);
  GSList *uris = soup_server_get_uris(server);
  assert(uris != nullptr);
  int port = g_uri_get_port(static_cast<GUri *>(uris->data));
  g_slist_free_full(uris, reinterpret_cast<GDestroyNotify>(g_uri_unref));

  std::string url = "http://127.0.0.1:" + std::to_string(port) + "/redirect";
  SoupSession *session = soup_session_new();
  SoupCookieJar *jar = soup_cookie_jar_new();
  soup_cookie_jar_set_accept_policy(jar, SOUP_COOKIE_JAR_ACCEPT_ALWAYS);
  soup_session_add_feature(session, SOUP_SESSION_FEATURE(jar));

  SoupMessage *msg = soup_message_new("POST", url.c_str());
  soup_message_set_flags(msg, SOUP_MESSAGE_NO_REDIRECT);
  GBytes *empty = g_bytes_new_static("", 0);
  soup_message_set_request_body_from_bytes(msg, nullptr, empty);
  g_bytes_unref(empty);

  struct CallCtx {
    LoopbackState *state;
    SoupMessage *msg;
    SoupCookieJar *jar;
  };
  CallCtx ctx{&state, msg, jar};
  soup_session_send_and_read_async(
      session, msg, G_PRIORITY_DEFAULT, nullptr,
      +[](GObject *src, GAsyncResult *res, gpointer data) {
        auto *c = static_cast<CallCtx *>(data);
        GError *err = nullptr;
        GBytes *bytes =
            soup_session_send_and_read_finish(SOUP_SESSION(src), res, &err);
        assert(!err);
        if (bytes) g_bytes_unref(bytes);
        c->state->status = soup_message_get_status(c->msg);
        const char *loc = soup_message_headers_get_one(
            soup_message_get_response_headers(c->msg), "Location");
        if (loc) c->state->location = loc;
        GSList *cookies = soup_cookie_jar_all_cookies(c->jar);
        for (GSList *l = cookies; l; l = l->next) {
          auto *ck = static_cast<SoupCookie *>(l->data);
          if (std::strcmp(soup_cookie_get_name(ck), "_t") == 0) {
            c->state->cookie_value = soup_cookie_get_value(ck);
          }
        }
        g_slist_free_full(cookies,
                          reinterpret_cast<GDestroyNotify>(soup_cookie_free));
        c->state->done = true;
      },
      &ctx);

  GMainContext *main_ctx = g_main_context_default();
  gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
  while (!state.done && g_get_monotonic_time() < deadline) {
    g_main_context_iteration(main_ctx, FALSE);
    g_usleep(1000);
  }

  assert(state.done);
  assert(state.status == SOUP_STATUS_FOUND);
  assert(state.location == "/target");
  assert(state.target_hits == 0);
  assert(state.cookie_value == "loopback-token");

  g_object_unref(msg);
  g_object_unref(jar);
  g_object_unref(session);
  soup_server_disconnect(server);
  g_object_unref(server);
}

int main() {
  test_json_parser();
  test_validation_and_cookie_matching();
  test_scenarios();
  test_libsoup_no_redirect_and_cookie_capture();
  std::puts("Native Linux session checks passed (14 scenarios + validation + JSON + loopback)");
  return 0;
}
