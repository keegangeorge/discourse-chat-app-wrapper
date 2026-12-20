#!/bin/sh
set -eu
cd "$(dirname "$0")/.."

if [ "$#" -gt 1 ] || { [ "$#" -eq 1 ] && [ "$1" != "--inspectable" ]; }; then
  echo "Usage: $0 [--inspectable]; use npm run release:linux for release archives." >&2
  exit 1
fi

inspectable=0
if [ "$#" -eq 1 ] && [ "$1" = "--inspectable" ]; then
  inspectable=1
fi

sh scripts/build-runtime.sh
./.runtime/tinyjs build

if [ "$inspectable" -eq 1 ]; then
  cat > dist/discourse-chat-inspectable <<'EOF'
#!/bin/sh
set -eu
DIR="$(cd "$(dirname "$0")" && pwd)"
# Enables F12 Web Inspector without turning on bridge protocol tracing
# (TINYJS_DEBUG=1 can expose authentication credentials in logs).
TINYJS_DEBUG=dev exec "$DIR/discourse-chat" "$@"
EOF
  chmod +x dist/discourse-chat-inspectable
  echo "Inspectable launcher helper written to dist/discourse-chat-inspectable"
fi
