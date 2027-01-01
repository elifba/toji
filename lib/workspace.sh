#!/bin/sh
# Blood requires real package directories below a single workspace root.
set -eu
unset CDPATH
export LC_ALL=C

root=${1:?missing build root}
goya=${2:?missing Goya checkout}
script_dir=$(cd -- "$(dirname -- "$0")" && pwd)
repo=$(cd -- "$script_dir/.." && pwd)
mkdir -p "$root"
root=$(cd "$root" && pwd)
goya=$(cd "$goya" && pwd)

stage=$(mktemp -d "$root/stage.XXXXXXXX") || exit
backup=$root/workspace.backup.$$
trap 'status=$?; rm -rf -- "$stage" || :; if [ -e "$backup" ] && [ ! -e "$root/workspace" ]; then mv -- "$backup" "$root/workspace" || :; fi; exit "$status"' EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 131' QUIT
trap 'exit 143' TERM

pin=$(sed -n 's/^ *toolchain: *"\([0-9.]*\)".*/\1/p' "$goya/workspace.blood")
[ -n "$pin" ] || { printf 'Missing Blood version in %s/workspace.blood\n' "$goya" >&2; exit 1; }

cat > "$stage/workspace.blood" <<EOF
Workspace {
    toolchain: "$pin"
    members: ["pdf", "engine", "prepare", "session", "cli", "cli_cpp"]
}
EOF

cat > "$stage/package.blood" <<EOF
Package {
    name: "toji"
    entry: "cli.main"
    deps: [Dep { name: "cli" }]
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
		if [ "$#" -eq 0 ]; then
			: > "$out"
			return 0
		fi
		shasum -a 256 -- "$@" > "$out"
	)
}

# Keep the Goya fingerprint independent of checkout and build locations.
(
	cd "$goya"
	find pdf -name '*.blood' -type f | LC_ALL=C sort > "$stage/goya.paths"
	printf '%s\n' package.lock pdf/vendor/blood/LICENSE >> "$stage/goya.paths"
)
hash_list "$goya" "$stage/goya.paths" "$stage/goya.hashes"
awk '{line=$0; sub(/^[^ ]+  /, "", line); h=$1; print line ":" h}' "$stage/goya.hashes" > "$stage/goya.manifest"
shasum -a 256 < "$stage/goya.manifest" | awk '{print $1}' > "$stage/goya.sha256"

version=$(tr -d '\r\n' < "$repo/VERSION")
[ -n "$version" ] || { printf 'Missing version in %s/VERSION\n' "$repo" >&2; exit 1; }

(
	cd "$repo/lib"
	find engine prepare session -name '*.blood' -type f | LC_ALL=C sort > "$stage/lib.paths"
)
hash_list "$repo/lib" "$stage/lib.paths" "$stage/inputs"
(
	cd "$repo/cli"
	{
		find . -maxdepth 1 -name '*.blood' -type f
		find cmd cpp -maxdepth 1 -name '*.blood' -type f
	} | LC_ALL=C sort > "$stage/cli.paths"
)
hash_list "$repo/cli" "$stage/cli.paths" "$stage/cli.hashes"
{
	cat "$stage/cli.hashes"
	(
		cd "$repo"
		shasum -a 256 -- VERSION lib/workspace.sh
	)
	(
		cd "$stage"
		shasum -a 256 -- workspace.blood package.blood goya.sha256
	)
} >> "$stage/inputs"

rm -f -- "$stage/goya.paths" "$stage/goya.hashes" "$stage/goya.manifest" "$stage/lib.paths" "$stage/cli.paths" "$stage/cli.hashes"

update_lock() {
	if [ ! -f "$root/package.lock" ] || ! cmp -s "$1" "$root/package.lock"; then
		lock_tmp=$root/package.lock.tmp.$$
		cp -- "$1" "$lock_tmp"
		mv -- "$lock_tmp" "$root/package.lock"
	fi
}

if cmp -s "$stage/inputs" "$root/workspace/inputs" &&
	cmp -s "$goya/package.lock" "$root/workspace/package.lock"; then
	update_lock "$root/workspace/package.lock"
	exit 0
fi

goya_sha=$(cat "$stage/goya.sha256")
cp -- "$goya/package.lock" "$stage/"
cp -R -- "$goya/pdf" "$repo/lib/engine" "$repo/lib/prepare" "$repo/lib/session" "$stage/"
mkdir -p "$stage/cli" "$stage/cli/cmd" "$stage/cli_cpp"
find "$repo/cli" -maxdepth 1 -name '*.blood' -type f -exec cp -- {} "$stage/cli/" \;
find "$repo/cli/cmd" -maxdepth 1 -name '*.blood' -type f -exec cp -- {} "$stage/cli/cmd/" \;
find "$repo/cli/cpp" -maxdepth 1 -name '*.blood' -type f -exec cp -- {} "$stage/cli_cpp/" \;
cat > "$stage/cli/build_info.blood" <<EOF
namespace cli

pub const VERSION: str = "$version"
pub const BLOOD_VERSION: str = "$pin"
pub const GOYA_SHA256: str = "$goya_sha"
EOF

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
