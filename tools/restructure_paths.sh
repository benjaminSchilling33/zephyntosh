#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# Rewrite references to the pre-restructure paths in the tracked text files
# of this repository (docs/layout.md):
#
#   app/maccon        -> app/zephyr-mac        (the firmware application)
#   app/boards/mac_*  -> app/zephyr-mac/boards/mac_*   (an even older path)
#   lib/maccon        -> subsys/maccon         (modules/mac-classic/...: the
#                                               opencode terminal)
#
# Idempotent: a second run changes nothing. Meant for branches started before
# the restructure: merge (or rebase), run this, review `git diff`, commit.
# It only rewrites paths; Kconfig symbols (CONFIG_MACCON_*), shell commands
# and file contents otherwise stay as they are. Files that a branch added
# under app/maccon/ or modules/mac-classic/lib/maccon/ themselves must still
# be moved with git mv (the script lists any it finds).
#
#   tools/restructure_paths.sh [--check] [PATH...]
#
#   --check  only list the files that would change (exit 1 if there are any)
#   PATH     limit to these files/directories (default: the whole repository)
set -euo pipefail

check=0
if [ "${1:-}" = "--check" ]; then
	check=1
	shift
fi

cd "$(git -C "$(dirname "$0")" rev-parse --show-toplevel)"
# This script and docs/layout.md name the old paths on purpose.
exclude=(":(exclude)tools/restructure_paths.sh" ":(exclude)docs/layout.md")

# Perl regexes; \b keeps e.g. maccon_app or app/maccon2 untouched. In
# aligned listings (path, then two or more spaces) the padding shrinks by
# the growth of the path (to at least two spaces) to keep the columns.
pat='\bapp/maccon\b|\bapp/boards/mac_|\blib/maccon\b'
subst='sub pad { my ($p, $s, $grow) = @_; $p . (length($s) >= 2 ? " " x (length($s) - $grow < 2 ? 2 : length($s) - $grow) : $s) }
s{\bapp/maccon\b(/?)( *)}{pad("app/zephyr-mac$1", $2, 4)}ge;
s{\bapp/boards/mac_}{app/zephyr-mac/boards/mac_}g;
s{\blib/maccon\b(/?)( *)}{pad("subsys/maccon$1", $2, 3)}ge'

# Leftover files in the old directories (need git mv, not a text rewrite).
stray="$(git ls-files -- app/maccon modules/mac-classic/lib/maccon)"
if [ -n "$stray" ]; then
	echo "restructure_paths: files still in the old directories (move them with git mv):" >&2
	echo "$stray" | sed 's/^/  /' >&2
fi

mapfile -t files < <(git grep -lIP "$pat" -- "${@:-.}" "${exclude[@]}" || true)
if [ ${#files[@]} -eq 0 ]; then
	echo "restructure_paths: nothing to do"
	exit 0
fi

if [ $check -eq 1 ]; then
	printf '%s\n' "${files[@]}"
	exit 1
fi

for f in "${files[@]}"; do
	perl -pi -e "$subst" -- "$f"
	echo "updated $f"
done
