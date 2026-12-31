#!/bin/sh
# Blood requires real package directories below a single workspace root.
set -eu
unset CDPATH
export LC_ALL=C

root=${1:?missing build root}
vein=${2:?missing Vein checkout}
mkdir -p "$root"
stage=$(mktemp -d "$root/stage.XXXXXXXX")
trap 'rm -rf "$stage"' EXIT

pin=$(sed -n 's/^ *toolchain: *"\([0-9.]*\)".*/\1/p' "$vein/workspace.blood")
[ -n "$pin" ] || { echo "Missing Blood version in $vein/workspace.blood" >&2; exit 1; }
cat > "$stage/workspace.blood" <<EOF
Workspace {
    toolchain: "$pin"
    members: ["pdf", "toji", "imprint", "engine"]
}
EOF
cp "$vein/package.lock" "$stage/"
cp -R "$vein/pdf" lib/toji lib/imprint lib/engine "$stage/"
(
	cd "$stage"
	find pdf -name '*.blood' -type f > paths
	sort -o paths paths
	echo package.lock >> paths
	# Keep the Vein fingerprint independent of checkout and build locations.
	xargs shasum -a 256 < paths > hashes
	awk '{print $2 ":" $1}' hashes > vein
	shasum -a 256 vein > hashes
	awk '{print $1}' hashes > vein.sha256
	find toji imprint engine -name '*.blood' -type f > paths
	sort -o paths paths
	xargs shasum -a 256 < paths > inputs
	shasum -a 256 workspace.blood vein.sha256 >> inputs
	rm paths hashes vein
)
if ! cmp -s "$stage/inputs" "$root/workspace/inputs"; then
	rm -rf "$root/workspace"
	mv "$stage" "$root/workspace"
fi
