#!/usr/bin/env bash
set -euo pipefail

REPO="amirreza-a2a/libreconnect"
APP_NAME="LibreConnect"
BIN_NAME="libreconnect"
METHOD="auto"
VERSION=""
UNINSTALL=0

# Colors (disabled if stdout is not a TTY)
if [ -t 1 ]; then
  C_RESET=$'\033[0m'
  C_BOLD=$'\033[1m'
  C_BLUE=$'\033[0;34m'
  C_GREEN=$'\033[0;32m'
  C_YELLOW=$'\033[0;33m'
  C_RED=$'\033[0;31m'
else
  C_RESET='' C_BOLD='' C_BLUE='' C_GREEN='' C_YELLOW='' C_RED=''
fi

info()  { printf '%s[INFO]%s %s\n' "$C_BLUE" "$C_RESET" "$*"; }
ok()    { printf '%s[OK]%s %s\n' "$C_GREEN" "$C_RESET" "$*"; }
warn()  { printf '%s[WARN]%s %s\n' "$C_YELLOW" "$C_RESET" "$*"; }
err()   { printf '%s[ERROR]%s %s\n' "$C_RED" "$C_RESET" "$*" >&2; exit 1; }

usage() {
  cat << 'EOF'
LibreConnect Linux Auto-Installer

Usage:
  curl -fsSL https://raw.githubusercontent.com/amirreza-a2a/libreconnect/main/install.sh | bash
  bash install.sh [OPTIONS]

Options:
  --method <auto|deb|rpm|arch|appimage|portable>
                    Installation method (default: auto-detect distro)
  --version <vX.Y.Z>
                    Install a specific release tag instead of latest
  --uninstall       Remove user-local AppImage/portable installation
  -h, --help        Show this help message
EOF
}

while [ $# -gt 0 ]; do
  case "$1" in
    --method)
      [ $# -ge 2 ] || err "--method requires a value"
      METHOD="$2"
      shift 2
      ;;
    --version)
      [ $# -ge 2 ] || err "--version requires a value"
      VERSION="$2"
      shift 2
      ;;
    --uninstall)
      UNINSTALL=1
      shift
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      err "Unknown option: $1 (use --help for usage)"
      ;;
  esac
done

case "$METHOD" in
  auto|deb|rpm|arch|appimage|portable) ;;
  *) err "Unsupported --method: $METHOD (choose auto, deb, rpm, arch, appimage, or portable)" ;;
esac

uninstall_local() {
  info "Removing user-local LibreConnect files..."
  rm -f "$HOME/.local/bin/$BIN_NAME"
  rm -rf "$HOME/.local/share/libreconnect"
  rm -f "$HOME/.local/share/applications/libreconnect.desktop"
  rm -f "$HOME/.local/share/icons/hicolor/512x512/apps/libreconnect.png"
  if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$HOME/.local/share/applications" 2>/dev/null || true
  fi
  if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q -t -f "$HOME/.local/share/icons/hicolor" 2>/dev/null || true
  fi
  ok "User-local installation removed."
  if command -v dpkg >/dev/null 2>&1 && dpkg -s libreconnect >/dev/null 2>&1; then
    warn "A system .deb package is also installed. Remove it with: sudo apt remove libreconnect"
  elif command -v rpm >/dev/null 2>&1 && rpm -q libreconnect >/dev/null 2>&1; then
    warn "A system .rpm package is also installed. Remove it with: sudo dnf remove libreconnect"
  elif command -v pacman >/dev/null 2>&1 && pacman -Q libreconnect >/dev/null 2>&1; then
    warn "A system Arch package is also installed. Remove it with: sudo pacman -R libreconnect"
  fi
  exit 0
}

if [ "$UNINSTALL" -eq 1 ]; then
  uninstall_local
fi

# Verify OS & architecture
[ "$(uname -s)" = "Linux" ] || err "This installer is for Linux only."
ARCH="$(uname -m)"
case "$ARCH" in
  x86_64|amd64) ;;
  *) err "Unsupported architecture: $ARCH (prebuilt binaries currently target x86_64)." ;;
esac

# HTTP downloader helper
fetch_stdout() {
  local url="$1"
  if command -v curl >/dev/null 2>&1; then
    curl -fsSL -H "Accept: application/vnd.github+json" "$url"
  elif command -v wget >/dev/null 2>&1; then
    wget -qO- --header="Accept: application/vnd.github+json" "$url"
  else
    err "Neither curl nor wget is installed. Please install curl and retry."
  fi
}

download_file() {
  local url="$1"
  local dest="$2"
  info "Downloading $(basename "$dest")..."
  if command -v curl >/dev/null 2>&1; then
    curl -fSL --progress-bar -o "$dest" "$url"
  else
    wget --show-progress -O "$dest" "$url"
  fi
}

# Resolve target version tag
if [ -z "$VERSION" ]; then
  info "Checking latest $APP_NAME release on GitHub..."
  API_JSON="$(fetch_stdout "https://api.github.com/repos/${REPO}/releases/latest" 2>/dev/null || true)"
  if [ -n "$API_JSON" ]; then
    VERSION="$(printf '%s\n' "$API_JSON" | awk -F'"' '/"tag_name"/ && !found {print $4; found=1}')"
  fi
  if [ -z "$VERSION" ]; then
    if command -v curl >/dev/null 2>&1; then
      LATEST_URL="$(curl -fsSL -o /dev/null -w '%{url_effective}' "https://github.com/${REPO}/releases/latest" 2>/dev/null || true)"
    elif command -v wget >/dev/null 2>&1; then
      LATEST_URL="$(wget -q --max-redirect=5 --server-response -O /dev/null "https://github.com/${REPO}/releases/latest" 2>&1 | awk '/^[[:space:]]*[Ll]ocation:/ {loc=$2} END {print loc}' | tr -d '\r' || true)"
    else
      LATEST_URL=""
    fi
    case "$LATEST_URL" in
      */tag/*) VERSION="${LATEST_URL##*/tag/}" ;;
    esac
    VERSION="${VERSION%%[?#]*}"
  fi
  [ -n "$VERSION" ] || err "Could not resolve latest release tag from GitHub."
else
  case "$VERSION" in
    v*) ;;
    *) VERSION="v${VERSION}" ;;
  esac
fi

info "Target version: ${C_BOLD}${VERSION}${C_RESET}"

# Auto-detect best installation method
has_fuse() {
  if [ -e /dev/fuse ]; then
    if command -v ldconfig >/dev/null 2>&1 && ldconfig -p 2>/dev/null | grep -q 'libfuse\.so\.2'; then
      return 0
    fi
    if [ -f /usr/lib/x86_64-linux-gnu/libfuse.so.2 ] || [ -f /usr/lib64/libfuse.so.2 ] || [ -f /usr/lib/libfuse.so.2 ]; then
      return 0
    fi
  fi
  return 1
}

detect_method() {
  local id="" id_like="" ver_id="" codename="" ubuntu_codename=""
  if [ -r /etc/os-release ]; then
    # shellcheck disable=SC1091
    . /etc/os-release
    id="${ID:-}"
    id_like="${ID_LIKE:-}"
    ver_id="${VERSION_ID:-}"
    codename="${VERSION_CODENAME:-}"
    ubuntu_codename="${UBUNTU_CODENAME:-}"
  fi

  # Ubuntu 24.04 (noble) and direct noble derivatives (e.g. Mint 22, Pop!_OS 24.04)
  if command -v apt-get >/dev/null 2>&1 && { [ "$codename" = "noble" ] || [ "$ubuntu_codename" = "noble" ]; }; then
    echo "deb"
    return
  fi

  # Arch Linux and derivatives (Manjaro, EndeavourOS, CachyOS, Garuda)
  if command -v pacman >/dev/null 2>&1 && { [ "$id" = "arch" ] || printf '%s' "$id_like" | grep -qw "arch"; }; then
    echo "arch"
    return
  fi

  # Fedora 41+ (native RPM requires RPM Fusion Free for mpv-libs/ffmpeg)
  if command -v dnf >/dev/null 2>&1 && [ "$id" = "fedora" ]; then
    local major="${ver_id%%.*}"
    if [ -n "$major" ] && [ "$major" -ge 41 ] 2>/dev/null; then
      if rpm -q rpmfusion-free-release >/dev/null 2>&1; then
        echo "rpm"
        return
      else
        warn "Fedora detected, but RPM Fusion Free is not enabled (required by native .rpm for libmpv/FFmpeg)." >&2
        warn "Using self-contained universal Linux build instead (pass --method rpm if you want the native RPM)." >&2
      fi
    fi
  fi

  # Fallback: AppImage if libfuse2 is available, otherwise portable tar.gz (zero FUSE dependency)
  if has_fuse; then
    echo "appimage"
  else
    echo "portable"
  fi
}

if [ "$METHOD" = "auto" ]; then
  METHOD="$(detect_method)"
fi

info "Selected installation method: ${C_BOLD}${METHOD}${C_RESET}"

BASE_URL="https://github.com/${REPO}/releases/download/${VERSION}"
TMP_DIR="$(mktemp -d)"
SUDO_PROMPTED=0
cleanup() {
  rm -rf "$TMP_DIR"
  if [ "$SUDO_PROMPTED" -eq 1 ] && [ -r /dev/tty ]; then
    stty sane </dev/tty 2>/dev/null || true
  fi
}
trap cleanup EXIT INT TERM

verify_checksum() {
  local file_path="$1"
  local file_name
  file_name="$(basename "$file_path")"
  local sums_file="$TMP_DIR/SHA256SUMS.txt"

  if [ ! -f "$sums_file" ]; then
    if ! download_file "${BASE_URL}/SHA256SUMS.txt" "$sums_file" 2>/dev/null; then
      warn "SHA256SUMS.txt not available for ${VERSION}; skipping checksum verification."
      return 0
    fi
  fi

  local expected
  expected="$(awk -v f="$file_name" '$2 == f || $2 == "*"f {print $1; exit}' "$sums_file")"
  if [ -z "$expected" ]; then
    warn "No checksum entry found for ${file_name}; skipping verification."
    return 0
  fi

  if command -v sha256sum >/dev/null 2>&1; then
    local actual
    actual="$(sha256sum "$file_path" | awk '{print $1}')"
    if [ "$actual" != "$expected" ]; then
      err "SHA-256 mismatch for ${file_name}! Expected ${expected}, got ${actual}."
    fi
    ok "SHA-256 checksum verified."
  fi
}

install_desktop_entry() {
  local exec_path="$1"
  local icon_src="${2:-}"
  local apps_dir="$HOME/.local/share/applications"
  local icons_dir="$HOME/.local/share/icons/hicolor/512x512/apps"

  mkdir -p "$apps_dir" "$icons_dir"

  if [ -n "$icon_src" ] && [ -f "$icon_src" ]; then
    cp -f "$icon_src" "$icons_dir/libreconnect.png"
  else
    # Fetch icon directly from repo as fallback
    download_file "https://raw.githubusercontent.com/${REPO}/${VERSION}/resources/icons/libreconnect.png" \
      "$icons_dir/libreconnect.png" 2>/dev/null || true
  fi

  cat > "$apps_dir/libreconnect.desktop" << EOF
[Desktop Entry]
Version=1.0
Type=Application
Name=LibreConnect
GenericName=Adobe Connect Client & Offline Player
Comment=Universal desktop client, offline ZIP recording player, batch downloader, and video exporter for Adobe Connect
Exec=${exec_path} %u
Icon=libreconnect
Terminal=false
Categories=Education;AudioVideo;Player;Video;
MimeType=x-scheme-handler/connectpro;x-scheme-handler/adobeconnect;
StartupNotify=true
StartupWMClass=libreconnect
Keywords=Adobe Connect;Online Class;Lecture;Player;Offline;Video;Meeting;
EOF

  if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$apps_dir" 2>/dev/null || true
  fi
  if command -v xdg-mime >/dev/null 2>&1; then
    xdg-mime default libreconnect.desktop x-scheme-handler/connectpro 2>/dev/null || true
    xdg-mime default libreconnect.desktop x-scheme-handler/adobeconnect 2>/dev/null || true
  fi
  if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q -t -f "$HOME/.local/share/icons/hicolor" 2>/dev/null || true
  fi
}

ensure_local_bin_hint() {
  case ":${PATH}:" in
    *":$HOME/.local/bin:"*) ;;
    *)
      warn "$HOME/.local/bin is not in your PATH. Add this to ~/.bashrc or ~/.zshrc:"
      printf '  export PATH="$HOME/.local/bin:$PATH"\n'
      ;;
  esac
}

run_sudo() {
  if [ "$(id -u)" -eq 0 ]; then
    "$@"
  elif command -v sudo >/dev/null 2>&1; then
    if sudo -n true 2>/dev/null; then
      sudo "$@"
    elif [ -r /dev/tty ]; then
      SUDO_PROMPTED=1
      stty sane </dev/tty 2>/dev/null || true
      sudo -v </dev/tty || err "sudo authentication failed."
      sudo "$@" </dev/tty
    else
      err "Root privileges are required for method '${METHOD}', and no interactive terminal (/dev/tty) is available for sudo. Run 'sudo -v' first or use --method appimage."
    fi
  else
    err "Root privileges are required for method '${METHOD}', but sudo is not available. Re-run with --method appimage or --method portable."
  fi
}

case "$METHOD" in
  deb)
    ASSET="LibreConnect-${VERSION}-ubuntu24.04-amd64.deb"
    download_file "${BASE_URL}/${ASSET}" "$TMP_DIR/${ASSET}"
    verify_checksum "$TMP_DIR/${ASSET}"
    info "Installing native Debian/Ubuntu package via apt..."
    if ! run_sudo apt-get update; then
      warn "apt-get update reported errors (for example, an unreachable third-party repository); continuing with package installation..."
    fi
    run_sudo apt-get install -y "$TMP_DIR/${ASSET}"
    ok "$APP_NAME ${VERSION} installed successfully! Launch it from your app menu or run: libreconnect"
    ;;

  rpm)
    ASSET="LibreConnect-${VERSION}-fedora41-x86_64.rpm"
    download_file "${BASE_URL}/${ASSET}" "$TMP_DIR/${ASSET}"
    verify_checksum "$TMP_DIR/${ASSET}"
    info "Installing native Fedora RPM package via dnf..."
    run_sudo dnf install -y "$TMP_DIR/${ASSET}"
    ok "$APP_NAME ${VERSION} installed successfully! Launch it from your app menu or run: libreconnect"
    ;;

  arch)
    ASSET="LibreConnect-${VERSION}-arch-x86_64.pkg.tar.zst"
    download_file "${BASE_URL}/${ASSET}" "$TMP_DIR/${ASSET}"
    verify_checksum "$TMP_DIR/${ASSET}"
    info "Installing native Arch Linux package via pacman..."
    run_sudo pacman -U --noconfirm "$TMP_DIR/${ASSET}"
    ok "$APP_NAME ${VERSION} installed successfully! Launch it from your app menu or run: libreconnect"
    ;;

  appimage)
    ASSET="LibreConnect-${VERSION}-x86_64.AppImage"
    download_file "${BASE_URL}/${ASSET}" "$TMP_DIR/${ASSET}"
    verify_checksum "$TMP_DIR/${ASSET}"
    INSTALL_DIR="$HOME/.local/share/libreconnect"
    mkdir -p "$INSTALL_DIR" "$HOME/.local/bin"
    cp -f "$TMP_DIR/${ASSET}" "$INSTALL_DIR/LibreConnect.AppImage"
    chmod +x "$INSTALL_DIR/LibreConnect.AppImage"
    ln -sf "$INSTALL_DIR/LibreConnect.AppImage" "$HOME/.local/bin/$BIN_NAME"
    install_desktop_entry "$HOME/.local/bin/$BIN_NAME"
    ok "$APP_NAME ${VERSION} (AppImage) installed to $HOME/.local/bin/$BIN_NAME"
    ensure_local_bin_hint
    ;;

  portable)
    ASSET="LibreConnect-${VERSION}-linux-x86_64-portable.tar.gz"
    download_file "${BASE_URL}/${ASSET}" "$TMP_DIR/${ASSET}"
    verify_checksum "$TMP_DIR/${ASSET}"
    INSTALL_DIR="$HOME/.local/share/libreconnect/portable"
    rm -rf "$INSTALL_DIR"
    mkdir -p "$INSTALL_DIR" "$HOME/.local/bin"
    info "Extracting portable bundle..."
    tar -xzf "$TMP_DIR/${ASSET}" -C "$INSTALL_DIR" --strip-components=1
    RUNNER="$INSTALL_DIR/run-libreconnect.sh"
    [ -x "$RUNNER" ] || RUNNER="$INSTALL_DIR/AppRun"
    [ -x "$RUNNER" ] || err "Could not find launcher script inside portable archive."
    ln -sf "$RUNNER" "$HOME/.local/bin/$BIN_NAME"
    ICON_FILE="$INSTALL_DIR/usr/share/icons/hicolor/512x512/apps/libreconnect.png"
    [ -f "$ICON_FILE" ] || ICON_FILE="$(find "$INSTALL_DIR" -name 'libreconnect.png' -type f 2>/dev/null | head -n 1 || true)"
    install_desktop_entry "$HOME/.local/bin/$BIN_NAME" "$ICON_FILE"
    ok "$APP_NAME ${VERSION} (Portable) installed to $INSTALL_DIR"
    ensure_local_bin_hint
    ;;
esac
