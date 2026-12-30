#!/usr/bin/env bash
# Share the native installer's checkout, cache, package and verification logic.
set -Eeuo pipefail
source "$(dirname "${BASH_SOURCE[0]}")/install_Qt.sh"
