#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
if [[ -f "$here/scripts/install.sh" ]]; then root=$here; else root=$(cd -- "$here/../.." && pwd -P); fi
exec bash "$root/scripts/install.sh" "$@"
