#!/bin/zsh
set -eu
cd "${0:A:h}"
python="$HOME/.platformio/penv/bin/python3"
if [[ ! -x "$python" ]]; then
  python=python3
fi
exec "$python" bridge/buddy.py "$@"
