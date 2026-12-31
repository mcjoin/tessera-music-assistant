#!/usr/bin/env bash
# Tessera's own check (tools/check.py of its plugins repository) on this plugin.
set -euo pipefail
here=$(pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git clone --quiet --depth 1 https://github.com/MaxGramser/tessera-plugins "$tmp/tessera-plugins"
python3 -c 'import yaml' 2>/dev/null || {
  python3 -m venv "$tmp/venv"
  "$tmp/venv/bin/pip" install --quiet pyyaml
  PATH="$tmp/venv/bin:$PATH"
}
python3 "$tmp/tessera-plugins/tools/check.py" "$here"
