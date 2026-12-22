# Discourse Chat App

A macOS and Linux webview app for one Discourse chat site at a time.

**[Download the latest release](https://github.com/pmusaraj/discourse-chat-app-wrapper/releases/latest)** — macOS 15+ (Apple Silicon) and Linux (`x86_64` and `arm64`, glibc 2.35+, WebKitGTK 4.1).

- **macOS:** Download the `.zip` under **Assets**, unzip it, and drag **Discourse Chat App.app** into **Applications**.
- **Linux (`.deb` / `.rpm` — recommended):** Your package manager reuses existing system GTK 3 and WebKitGTK 4.1 packages and installs them automatically only if missing:
  - Debian / Ubuntu / Mint / Pop!_OS: `sudo apt install ./Discourse-Chat-<version>-linux-<arch>.deb`
  - Fedora / RHEL / Rocky / Alma: `sudo dnf install ./Discourse-Chat-<version>-linux-<arch>.rpm`
  - openSUSE: `sudo zypper install ./Discourse-Chat-<version>-linux-<arch>.rpm`
- **Linux (`.AppImage` / portable `.tar.gz`):** Download the `.AppImage` (`chmod +x` and run) or `.tar.gz` (extract and run `./discourse-chat/discourse-chat`). These reuse your existing system GTK 3 and WebKitGTK 4.1 libraries (often already present on GNOME desktops); if missing, install them manually:
  - Debian / Ubuntu: `sudo apt install libgtk-3-0 libwebkit2gtk-4.1-0`
  - Fedora: `sudo dnf install gtk3 webkit2gtk4.1`
  - Arch: `sudo pacman -S gtk3 webkit2gtk-4.1`

---

## Screenshots

Home with saved sites and their session status:

![Discourse Chat App main screen](assets/main-screen-updated.png)

Chat on meta.discourse.org:

![Discourse Meta chat in the macOS app](assets/meta-chat-updated.png)

See the [Windows and Linux E2E CI plan](docs/cross-platform-e2e-ci-plan.md)
for the proposed native test coverage, runner setup, and implementation order.

## Run locally

```sh
npm run setup
npm start
```

Build and open the standalone app:

```sh
# macOS
npm run build
open "dist/Discourse Chat App.app"

# Linux
npm run build
./dist/discourse-chat
```

On Linux, building from source requires a C++17 toolchain, `pkg-config`, Python 3, `curl`, GTK 3, and WebKitGTK 4.1 dev packages:

- Debian / Ubuntu: `sudo apt-get install build-essential pkg-config libgtk-3-dev libwebkit2gtk-4.1-dev libx11-dev python3 curl`
- Fedora: `sudo dnf install gcc-c++ pkgconf-pkg-config gtk3-devel webkit2gtk4.1-devel libX11-devel python3 curl`
- Arch: `sudo pacman -S base-devel pkgconf gtk3 webkit2gtk-4.1 libx11 python curl`

Building full release packages (`npm run release:linux`) also requires `rpm` (`rpmbuild`) and `dpkg-deb` (preinstalled on Debian/Ubuntu).

### Inspectable local build

```sh
npm run build:inspectable
# Quit the running chat app before opening this copy.
# macOS:
open "dist/Discourse Chat App.app"
# Linux:
./dist/discourse-chat-inspectable
```

On macOS, this enables TinyJS's **Develop > Show Web Inspector** (Cmd+Option+I)
without enabling bridge protocol tracing. On Linux, `dist/discourse-chat-inspectable`
launches with `TINYJS_DEBUG=dev` so **F12** opens the WebKitGTK Inspector without
enabling bridge protocol tracing. The webview is also available in
Safari's **Develop > [your Mac]** menu on macOS. Use Memory and JavaScript Allocations
recordings to investigate retained chat content and graphics growth.

The build uses the same bundle identifier and session storage as the normal
app; do not run both copies at once. Restarting loses the old process's heap,
so capture any diagnostics first and reproduce the growth in this build.
The output replaces the local `dist` app, not the installed `/Applications`
copy. Ordinary `npm run build` and release builds remain non-inspectable.

The runtime is pinned to TinyJS v0.83.2. Setup/build apply small, reproducible
platform patches from `native/chat-session.inc` (macOS) or
`native/chat-session-linux.inc` (Linux) using `scripts/build-runtime.sh`.
The first run downloads the pinned source archive, verifies its checksum, and
compiles the launcher. On macOS this requires Xcode (including `actool` for the
app-icon asset catalog), Python 3, and network access. On Linux it links only
GTK 3 and WebKitGTK 4.1 (plus X11 when present) — unused optional TinyJS
dependencies (AppIndicator, PipeWire, XTest) are omitted for portability.
No global runtime installation is changed. The launcher patch
adds backend-only Home navigation and session-cookie operations; neither is
exposed to remote pages. This local launcher build omits TinyJS's optional AI shim.

Local macOS builds use an available Apple Development signing identity, otherwise ad-hoc
signing. Local builds are not notarized for distribution. The bundle identifier remains
`org.discourse.dev.chat.tinyjs.poc`, preserving existing WebKit session storage.

Packaged macOS apps include **Check for Updates…** and **Automatically Check for Updates**
in the application menu (Sparkle auto-updates are macOS-only). See [updates and releases](docs/releases.md) for
Developer ID signing, notarization, Linux `.deb`/`.rpm`/`.tar.gz`/`.AppImage` packaging, GitHub release secrets, and the update feed.
Versions through 0.2.6 need a manual upgrade to 0.2.7 or later: the repository
rename changed the update-feed address.

## Home and sessions

Every launch starts on Home in the main webview. Saved sites appear with a live
session status. **Open** becomes available only after the server confirms
a valid session; selecting the site checks again. Expired sessions show **Log in**
and “Re-authenticate with this site”; Log in starts browser authentication for
that site. Unreachable sites remain disabled. Sessions are checked automatically whenever Home opens.

Enter a site's main HTTPS address and click **Authenticate** to authenticate in
the default browser. Subfolder installations are not supported. This is the only
login option. Existing browser cookies, passkeys, and SSO work in the browser.
With saved sites, expand **Add a new site** to reveal an address form prefilled
with `https://`. It starts collapsed and resets to `https://` whenever reopened.
Without saved sites, Home shows introductory copy and expands **Add your first site**
automatically. Addresses entered without a scheme receive the `https://` prefix. Reauthenticating a
saved site keeps this form collapsed; approval controls appear separately.
**Your sites** and **Add a new site** are mutually exclusive disclosure sections.
Your sites starts expanded when saved sites exist.
There is no secondary picker window or Sites menu.

Use **Chat > Home** (Cmd+0 on macOS, Ctrl+0 on Linux) to return to the intro screen without logging out.
The **Chat** menu lists saved sites by name; Cmd+1 through Cmd+9 (Ctrl+1 through Ctrl+9 on Linux) switch to the first nine sites.
On Linux, the app uses a native window frame with a GTK menu bar (including **Edit** and **Chat > Quit** / Ctrl+Q), persistent SQLite cookies under `$XDG_DATA_HOME/org.discourse.dev.chat.tinyjs.poc/webkit/cookies.sqlite` (`0700`), and freedesktop desktop notifications.
**Chat > Desktop Notifications** toggles the saved notification preference.
Authentication errors appear in the webview. **Chat > Log Out** ends the selected WebKit session,
retains the saved site for reauthentication, and returns Home. Failed logout preserves the session
and reports an error on Home. Logout follows the site’s session policy and does not clear the external browser’s
cookies or an identity provider’s session.

The app blocks site login/authentication navigations and returns Home when a
session expires. Remote page content remains covered until Discourse has an
authenticated current user and renders chat. Recovery offers Home and Retry;
it never offers to reveal the site's login screen.

## Temporary Dev menu

- **Remove All Sessions and Sites** clears this app’s WebKit website data and saved
  site list, returning it to the initial Home screen. It does not clear browser data.
- **Log Out All Sites** sends CSRF-protected logout requests for saved sites and
  removes their local cookies, retaining the site list for reauthentication.
- **Log Out Current Site** does the same for the open chat site.
- **Test Notification in 5 Seconds** requests macOS notification permission and
  sends a diagnostic notification, including from Home. This explicit test bypasses
  the app’s notification toggle and focus suppression; macOS still controls delivery.

Dev reset/logout waits for existing native session checks to finish before changing
cookies. Unreachable sites are reported on Home so logout failures can be retried.

## Browser authentication

Sites advertising `Auth-Api-Device-Code: true` use device authorization: the app
displays a code, opens the site's approval page in the default browser, and polls
for approval at the server's interval, backing off after rate limits.

Other sites use the same browser authentication action with a paste fallback:
approve access, copy the encrypted authorization code shown by Discourse, paste
it into Home, and click **Continue to chat**.

Both flows request a temporary `write` API key to call `/user-api-key/otp.json`.
Discourse disallows `one_time_password` scope in device authorization; that scope
also does not authorize the POST exchange endpoint. The key is revoked after the
exchange, including on exchange failures. Revocation failures are logged; unused
keys can be removed in the site's Apps preferences. Cancellation before the app
receives a key cannot revoke an authorization already issued in the browser.

Native code uses an ephemeral network session seeded only with the selected
site's WebKit cookies. It obtains a CSRF token, POSTs the one-time login token,
verifies `/session/current.json`, and copies the session cookies back into WebKit
before opening chat. It never displays the site's login or OTP confirmation UI.
Redirects are not followed. The expected OTP response must point to the same
site's root; external redirects fail closed. Session checks distinguish expired
authentication from network/server failures.

No browser callback handler is registered. `discourse://auth_redirect` is only
a server-validated parameter for the JSON OTP exchange; the app never opens it.
Sites must allow this address, User API keys, `write` scope, one-time passwords,
and OAEP encryption. Unsupported sites show an error rather than embedded login.

Pending authorization expires within ten minutes and exists only in memory.
Each attempt uses RSA-2048/OAEP-SHA1 and a random nonce. Private keys, API keys,
and one-time tokens are not persisted or logged. WebKit owns persistent session
cookies. Preferences contain only site addresses, notification preference, and
an installation-specific client ID. Only the local main webview can select a
site or initiate authentication.

## Chat and validation

The injected layout removes the site header and forum sidebar on chat routes.
Avatar and mention clicks open user or group cards in chat, while forum topics,
profile links, and external links open in the default browser. The chat
notification listener uses Discourse's current-user and MessageBus services;
notifications are scoped to the selected site and suppressed while focused.

```sh
npm test
sh scripts/test-native.sh
# Linux headless GUI smoke test (requires xvfb-run and dbus-run-session):
dbus-run-session -- xvfb-run -a npm run test:smoke:linux
```

JavaScript checks cover browser authentication, session selection, Home,
expiration, navigation guards, and notifications. Native tests exercise cookie
isolation, CSRF/OTP handoff, session validation, and rejection of redirects using
mock responses. These do not establish that live authentication works on every
Discourse installation.

Manual acceptance:

1. Launch with saved cookies: confirm Home appears and checks the listed sites.
2. Open a valid session, return Home, and choose another site.
3. Authenticate a new site in the browser; chat should open without a login form.
4. Cancel/retry authentication; test an expired session and an unreachable site.
5. Quit/reopen: Home should appear again and the valid session remain selectable.
6. Log out and confirm the site disappears from the saved list.

The icon in `assets/discourse-chat.svg` adapts the
[Discourse logo](https://www.discourse.org/a/img/logo-icon.svg) with typing dots
and a macOS icon tile. `assets/discourse-chat.png` is the build input.
Packaged builds compile it into an app-icon asset catalog and an `.icns` fallback
before signing, so macOS system surfaces can resolve the app's icon by name.

## Live end-to-end test (do1)

This opt-in macOS test uses `do1.musaraj.com` in the `do1` container on SSH host
`do-hermes`. It creates the nonstaff `chat_wrapper_e2e` account and a private
**Chat Wrapper E2E** category/channel, accessible to its test group and staff.
It does not change the site's login settings or send email. Each run leaves one
uniquely labeled message in that channel for inspection.

Prerequisites: Node 24+, the local runtime (`npm run setup`), Xcode Command Line
Tools, Python 3, a logged-in macOS desktop, and working `ssh do-hermes` access.

```sh
npm ci
npx playwright install chromium
npm run test:e2e
```

Use `E2E_HEADED=1 npm run test:e2e` to watch the separate Chromium window. The
native app window is visible in either mode. This is a live integration test;
`npm test` remains the offline unit suite.

The test provisions a valid encrypted session cookie over SSH and seeds it in
a fresh browser context for the fixture user (do1 disables local login). It clicks
**Authenticate** in the actual app Home, enters the device code in Chromium,
and approves access. Production authentication code then polls, exchanges the
key for a native WebKit session, and revokes the temporary API key. The driver
types and submits a message using the webview composer, checks Home's saved
session and **Open**, and verifies the message's author/content/channel on the
server. It exercises browser approval and the real native cookie handoff;
it substitutes isolated Chromium for the OS default browser and starts with a
provisioned browser session. It does not test initial login, SSO, email delivery,
or default-browser launching.

Credentials are generated in `.env.e2e.local`, with owner-only permissions
(`0600`), and excluded by `.gitignore`. Never force-add this file. The temporary browser
cookie is removed from the file after seeding the browser. `.e2e/` is also ignored and private; it contains
build output, screenshots (`home.png`, `message-sent.png`, `saved-session.png`,
`browser-approved.png`), and `result.json`. Each run also saves every captured
app/browser screen in chronological order under `.e2e/runs/<run-id>/`, with an
`index.html` gallery. The gallery includes the initial browser session, Home,
site address, pending approval, browser authorization and code entry, approval
confirmation, chat, message composition/send, saved session, expanded Add Site,
and reopened chat. App captures are exported from the webview as PDF/PNG;
browser captures use Playwright. Do not enable full TinyJS protocol
tracing during authentication; it can contain credentials.

The test compiles a disposable copy of the native launcher with a nonpersistent
WK data store and uses in-memory app preferences. Your normal app's sessions
and browser profile are untouched. Runs are serialized with `.e2e/run.lock`.
Test-only driver APIs are absent from the production app.

On success or failure, the runner closes the test app/browser and revokes all
sessions, API keys, and email-login tokens belonging to this dedicated user.
The user, private channel, and messages remain reusable. After a forced kill,
ensure no test is running, remove the stale `.e2e/run.lock` directory, then run:

```sh
npm run test:e2e:cleanup
```


Home uses right-aligned chevrons for its disclosure sections. During browser
approval, sign-in, and opening chat, a full-window blurred overlay displays a
pulse and activity-specific status. Approval codes, paste input, and Cancel stay
above the blur. The pulse respects reduced-motion preferences. The loading
presentation continues in the chat webview until the authenticated chat UI is
ready. Renaming the app to Discourse Chat App preserves its bundle identifier
and existing saved sessions.
