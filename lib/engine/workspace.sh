#!/bin/sh
# Blood requires real package directories below a single workspace root.
set -eu
unset CDPATH
export LC_ALL=C

root=${1:?missing build root}
vein=${2:?missing Vein checkout}
mkdir -p "$root"
root=$(cd "$root" && pwd)
vein=$(cd "$vein" && pwd)

stage=$(mktemp -d "$root/stage.XXXXXXXX") || exit
backup=$root/workspace.backup.$$
trap 'status=$?; rm -rf -- "$stage" || :; exit "$status"' EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 131' QUIT
trap 'exit 143' TERM

pin=$(sed -n 's/^ *toolchain: *"\([0-9.]*\)".*/\1/p' "$vein/workspace.blood")
[ -n "$pin" ] || { printf 'Missing Blood version in %s/workspace.blood\n' "$vein" >&2; exit 1; }

cat > "$stage/workspace.blood" <<EOF
Workspace {
    toolchain: "$pin"
    members: ["pdf", "toji", "imprint", "engine"]
}
EOF

hash_list() {
	base=$1
	list=$2
	out=$3
	(
		cd "$base"
		set --
		while IFS= read -r path; do
			set -- "$@" "$path"
		done < "$list"
		shasum -a 256 -- "$@" > "$out"
	)
}

# Keep the Vein fingerprint independent of checkout and build locations.
(
	cd "$vein"
	find pdf -name '*.blood' -type f | LC_ALL=C sort > "$stage/vein.paths"
	printf '%s\n' package.lock pdf/vendor/blood/LICENSE >> "$stage/vein.paths"
)
hash_list "$vein" "$stage/vein.paths" "$stage/vein.hashes"
awk '{line=$0; sub(/^[^ ]+  /, "", line); h=$1; print line ":" h}' "$stage/vein.hashes" > "$stage/vein.manifest"
shasum -a 256 < "$stage/vein.manifest" | awk '{print $1}' > "$stage/vein.sha256"

(
	cd lib
	find toji imprint engine -name '*.blood' -type f | LC_ALL=C sort > "$stage/lib.paths"
)
hash_list lib "$stage/lib.paths" "$stage/inputs"
(
	cd "$stage"
	shasum -a 256 -- workspace.blood vein.sha256
) >> "$stage/inputs"

rm -f -- "$stage/vein.paths" "$stage/vein.hashes" "$stage/vein.manifest" "$stage/lib.paths"

update_lock() {
	if [ ! -f "$root/package.lock" ] || ! cmp -s "$1" "$root/package.lock"; then
		lock_tmp=$root/package.lock.tmp.$$
		cp -- "$1" "$lock_tmp"
		mv -- "$lock_tmp" "$root/package.lock"
	fi
}

if cmp -s "$stage/inputs" "$root/workspace/inputs" &&
	cmp -s "$vein/package.lock" "$root/workspace/package.lock"; then
	update_lock "$root/workspace/package.lock"
	exit 0
fi

cp -- "$vein/package.lock" "$stage/"
cp -R -- "$vein/pdf" lib/toji lib/imprint lib/engine "$stage/"

rm -rf -- "$backup"
if [ -e "$root/workspace" ]; then
	mv -- "$root/workspace" "$backup"
fi
if mv -- "$stage" "$root/workspace"; then
	rm -rf -- "$backup"
else
	status=$?
	if [ -e "$backup" ] && [ ! -e "$root/workspace" ]; then
		mv -- "$backup" "$root/workspace" || :
	fi
	exit "$status"
fi

update_lock "$root/workspace/package.lock"
