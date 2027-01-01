#!/usr/bin/env bash
# Tessera's own check (tools/check.py of its plugins repository) on this plugin.
set -euo pipefail
here=$(pwd)
# The editor draws the plugin in a browser, where a component has no loop and no scheduler: it would not build there.
if grep -nE '\b(defer|set_timeout|set_interval|set_retry)\(|void loop\(\)' components/music_assistant/*.cpp components/music_assistant/*.h; then
  echo "::error::not there in the editor's preview (Tessera, docs/EMULATOR_ARCHITECTURE.md): use lv_async_call or on_tick"
  exit 1
fi
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git clone --quiet --depth 1 https://github.com/MaxGramser/tessera-plugins "$tmp/tessera-plugins"
python3 -c 'import yaml' 2>/dev/null || {
  python3 -m venv "$tmp/venv"
  "$tmp/venv/bin/pip" install --quiet pyyaml
  PATH="$tmp/venv/bin:$PATH"
}
python3 "$tmp/tessera-plugins/tools/check.py" "$here"
