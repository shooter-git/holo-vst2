#!/bin/sh
# The VST 2 add-on for HO[LO] Engine (holo-vst2), for you alone (no administrator). Linux or macOS, in a
# terminal:
#
#   curl -fsSL https://github.com/shooter-git/holo-vst2/releases/latest/download/install.sh | sh
#
# It reads what the latest release offers (holo-addon.json), downloads the add-on for this computer,
# checked against its sha256, and puts it in HO[LO] Engine's add-ons folder (~/.config/holo-engine/addons/
# vst2 on Linux, ~/Library/Application Support/HOLO Engine/addons/vst2 on macOS). Start HO[LO] Engine again
# and it finds it; with HO[LO] Engine 0.24.0 or later it keeps the add-on up to date from then on. Run it
# again to repair it.
#
# Settings, for testing: HOLO_ENGINE_ADDONS (HO[LO] Engine's add-ons folder: the first it names), and
# HOLO_VST2_RELEASE_BASE (another release's folder). POSIX sh, run from its last line; it reads nothing from
# its input (that's the script).
set -eu

say() { printf '%s\n' "$*"; }
fail() {
  printf '\nThe VST 2 add-on was not installed: %s\n' "$*" >&2
  exit 1
}

# https only, except from this computer itself by its address and a port (a release served from a
# folder here): no user part (http://127.0.0.1:1@elsewhere/ is elsewhere)
allowed() {
  case $1 in
    *@*) return 1 ;;
    https://*) return 0 ;;
    http://127.0.0.1:*/*) rest=${1#http://127.0.0.1:} ;;
    http://localhost:*/*) rest=${1#http://localhost:} ;;
    *) return 1 ;;
  esac
  case ${rest%%/*} in
    '' | *[!0-9]*) return 1 ;;
    *) return 0 ;;
  esac
}

# downloaded whole, and kept only when its sha256 is the release's
get_checked() {
  allowed "$1" || fail "a download isn't on https: $1"
  printf '%s' "$3" | grep -Eq '^[0-9a-fA-F]{64}$' || fail "the release doesn't say what $1 should be"
  fetch "$1" "$2" || fail "couldn't download $1"
  want=$(printf '%s' "$3" | tr 'A-F' 'a-f')
  if [ "$(sha_of "$2")" != "$want" ]; then
    rm -f "$2"
    fail "$1 isn't what the release says it is (its checksum doesn't match)"
  fi
}

# the whole zip into a folder: unzip where there is one, else Python's (every Mac has unzip)
unzip_all() {
  if command -v unzip >/dev/null 2>&1; then
    unzip -q "$1" -d "$2"
  elif command -v python3 >/dev/null 2>&1; then
    python3 -c 'import sys, zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])' "$1" "$2"
  else
    fail 'it needs unzip (or python3) to unpack the add-on'
  fi
}

main() {
  case "$(uname -s)" in
    Linux)
      case "$(uname -m)" in
        x86_64 | amd64) key=linux-x64 ;;
        *) fail "the add-on is for 64-bit Intel/AMD Linux (this computer is $(uname -m))" ;;
      esac
      addons=${XDG_CONFIG_HOME:-$HOME/.config}/holo-engine/addons
      ;;
    Darwin)
      key=darwin
      addons="$HOME/Library/Application Support/HOLO Engine/addons"
      ;;
    *) fail "this installer is for Linux and macOS (this computer runs $(uname -s))" ;;
  esac
  if [ -n "${HOLO_ENGINE_ADDONS:-}" ]; then addons=${HOLO_ENGINE_ADDONS%%:*}; fi
  base=${HOLO_VST2_RELEASE_BASE:-https://github.com/shooter-git/holo-vst2/releases/latest/download/}
  case $base in */) ;; *) base="$base/" ;; esac

  if command -v curl >/dev/null 2>&1; then
    fetch() { curl -fsSL --proto-redir =https --retry 3 --retry-delay 2 -o "$2" "$1"; }
  elif command -v wget >/dev/null 2>&1; then
    fetch() { wget -q --tries=3 -O "$2" "$1"; }
  else
    fail 'it needs curl or wget to download the add-on'
  fi
  if command -v sha256sum >/dev/null 2>&1; then
    sha_of() { sha256sum <"$1" | cut -d' ' -f1; }
  elif command -v shasum >/dev/null 2>&1; then
    sha_of() { shasum -a 256 <"$1" | cut -d' ' -f1; }
  else
    fail 'it needs sha256sum (or shasum) to check what it downloads'
  fi

  say 'Installing the VST 2 add-on for HO[LO] Engine, for you alone (no administrator needed)'
  tmp=$(mktemp -d "${TMPDIR:-/tmp}/holo-vst2-install.XXXXXX") || fail "can't make a folder to download into"
  dir="$addons/vst2"
  # (folders starting with a dot are never add-ons: HO[LO] Engine passes them by meanwhile)
  staged="$addons/.vst2.install"
  trap 'rm -rf "$tmp" "$staged"' EXIT

  described="${base}holo-addon.json"
  allowed "$described" || fail "releases are read over https only: $base"
  fetch "$described" "$tmp/holo-addon.json" || fail "couldn't download $described"
  flat=$(tr -d ' \t\r\n' <"$tmp/holo-addon.json")
  case $flat in *'"format":"holo-addon","id":"vst2"'*) ;; *) fail "the release's description isn't one this installer can read" ;; esac
  version=$(printf '%s' "$flat" | sed -n 's/.*"version":"\([0-9A-Za-z][0-9A-Za-z.+_-]*\)".*/\1/p')
  entry=$(printf '%s' "$flat" | sed -n "s/.*\"$key\":{\"url\":\"\([^\"]*\)\",\"sha256\":\"\([0-9a-fA-F]*\)\".*/\1 \2/p")
  [ -n "$version" ] && [ -n "$entry" ] || fail "this release has nothing for this computer ($key)"
  url=${entry% *}
  case $url in http://* | https://*) ;; *) url="$base$url" ;; esac
  say "  holo-vst2 $version"
  get_checked "$url" "$tmp/holo-vst2.zip" "${entry#* }"

  mkdir -p "$addons"
  rm -rf "$staged"
  unzip_all "$tmp/holo-vst2.zip" "$staged" || fail "couldn't unpack $url"
  [ -f "$staged/module.json" ] && [ -f "$staged/holo-vst2" ] || fail "holo-vst2 $version's zip isn't the add-on"
  chmod 755 "$staged/holo-vst2"
  # in place whole: the one there moved aside, then the new one renamed into its place
  rm -rf "$addons/.vst2.old"
  if [ -e "$dir" ]; then mv "$dir" "$addons/.vst2.old"; fi
  mv "$staged" "$dir"
  rm -rf "$addons/.vst2.old"

  say "The VST 2 add-on is in $dir."
  say 'Start HO[LO] Engine again: its log says "Plugin format module: VST2", and your VST 2 plugins are in the'
  say "studio's lists after its next look (Settings > Plugins: Look for new ones)."
}

main
exit 0
