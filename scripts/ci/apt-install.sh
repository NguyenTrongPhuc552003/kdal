#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Install Debian/Ubuntu packages on a CI runner: apt-get update, then
# install. GitHub's hosted Ubuntu images carry third-party apt sources
# (packages.microsoft.com and others) that sometimes answer 403 or lose
# their signature; apt-get update then fails although the Ubuntu archive
# answered (haven, run 48924959428). On such a failure the
# third-party sources are dropped and the update is retried once; none of
# the packages KDAL's jobs install come from them. Same script as haven's
# scripts/ci/apt-install.sh (haven #279).
#
# Usage: scripts/ci/apt-install.sh PACKAGE...
set -eu

if [ "$(id -u)" = 0 ]; then SUDO=; else SUDO=sudo; fi
APT="$SUDO apt-get -o Acquire::Retries=5"

if ! $APT update -qq; then
	echo "apt-install: apt-get update failed; retrying without third-party sources" >&2
	for f in /etc/apt/sources.list.d/*; do
		case "$(basename "$f")" in
		ubuntu.sources | debian.sources) ;;
		*) [ -e "$f" ] && echo "apt-install: dropping $f" >&2 && $SUDO rm -f "$f" ;;
		esac
	done
	$APT update -qq
fi
$APT install -y -qq --no-install-recommends "$@"
