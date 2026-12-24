#!/usr/bin/env bash
# Native GPU presentation checks must not create test windows on the user's
# compositor. This private headless Mutter instance never replaces the desktop.
set -eu

if test "${1:-}" != --private-session; then
    exec dbus-run-session -- bash "$0" --private-session "$@"
fi
shift
if test "$#" -eq 0; then
    echo "Usage: bash scripts/test-isolated-wayland.sh TEST_EXECUTABLE [TEST_ARGUMENTS...]" >&2
    exit 2
fi

test_root=$(mktemp -d "${TMPDIR:-/tmp}/remote-wayland-test.XXXXXX")
export XDG_RUNTIME_DIR="$test_root/runtime"
export XDG_CONFIG_HOME="$test_root/config"
export XDG_DATA_HOME="$test_root/data"
export XDG_CACHE_HOME="$test_root/cache"
export GSETTINGS_BACKEND=keyfile GNOME_SHELL_SESSION_MODE=user
export GDK_BACKEND=wayland QT_QPA_PLATFORMTHEME=generic GIO_USE_VFS=local
export NO_AT_BRIDGE=1 GTK_A11Y=none
mkdir -p "$XDG_RUNTIME_DIR" "$XDG_CONFIG_HOME" "$XDG_DATA_HOME" "$XDG_CACHE_HOME"
chmod 700 "$XDG_RUNTIME_DIR"
unset DISPLAY WAYLAND_DISPLAY QT_SCALE_FACTOR QT_SCREEN_SCALE_FACTORS
unset QT_AUTO_SCREEN_SCALE_FACTOR QT_ENABLE_HIGHDPI_SCALING
# Conda activation can restrict GLVND to its Mesa-only vendor manifests, hiding
# the host NVIDIA Vulkan/EGL implementation. This change is private to tests;
# never rewrite the desktop's environment or installed graphics configuration.
unset __EGL_VENDOR_LIBRARY_DIRS __EGL_VENDOR_LIBRARY_FILENAMES

# These settings are written only to this test's private keyfile directory.
gsettings set org.gnome.shell disable-user-extensions true
gsettings set org.gnome.mutter experimental-features "['scale-monitor-framebuffer']"
mkdir -p "$XDG_DATA_HOME/gnome-shell/modes"
cp "$(dirname "$0")/test-gnome-mode.json" "$XDG_DATA_HOME/gnome-shell/modes/remote-test.json"
gnome-shell --headless --wayland --no-x11 --sm-disable \
    --mode=remote-test \
    --virtual-monitor=3840x2160 --virtual-monitor=2560x1440 \
    --wayland-display=remote-test >"$test_root/compositor.log" 2>&1 &
compositor_pid=$!
trap 'kill "$compositor_pid" 2>/dev/null || true; wait "$compositor_pid" 2>/dev/null || true; echo "Isolated Wayland logs: $test_root"' EXIT
for attempt in {1..100}; do
    if test -S "$XDG_RUNTIME_DIR/remote-test"; then break; fi
    if ! kill -0 "$compositor_pid" 2>/dev/null; then
        tail -60 "$test_root/compositor.log"
        exit 1
    fi
    sleep 0.1
done
if ! test -S "$XDG_RUNTIME_DIR/remote-test"; then
    echo "Private compositor did not become ready" >&2
    tail -60 "$test_root/compositor.log"
    exit 1
fi

monitor_ready=false
for attempt in {1..100}; do
    if monitor_state=$(gdbus call --session --dest org.gnome.Mutter.DisplayConfig \
        --object-path /org/gnome/Mutter/DisplayConfig \
        --method org.gnome.Mutter.DisplayConfig.GetCurrentState 2>"$test_root/display-ready.log"); then
        monitor_ready=true
        break
    fi
    if ! kill -0 "$compositor_pid" 2>/dev/null; then break; fi
    sleep 0.1
done
if ! "$monitor_ready"; then
    cat "$test_root/display-ready.log"
    tail -60 "$test_root/compositor.log"
    exit 1
fi
monitor_serial=${monitor_state#*uint32 }
monitor_serial=${monitor_serial%%,*}
gdbus call --session --dest org.gnome.Mutter.DisplayConfig \
    --object-path /org/gnome/Mutter/DisplayConfig \
    --method org.gnome.Mutter.DisplayConfig.ApplyMonitorsConfig "$monitor_serial" 1 \
    "[(0, 0, 1.5, 0, true, [('Meta-0', '3840x2160@60.000', {})]), (2560, 0, 1.0, 0, false, [('Meta-1', '2560x1440@60.000', {})])]" \
    "{}" >"$test_root/monitors.log"
gdbus call --session --dest org.gnome.Mutter.DisplayConfig \
    --object-path /org/gnome/Mutter/DisplayConfig \
    --method org.gnome.Mutter.DisplayConfig.GetCurrentState >>"$test_root/monitors.log"

export WAYLAND_DISPLAY=remote-test QT_QPA_PLATFORM=wayland
export QSG_RHI_BACKEND="${REMOTE_TEST_RHI_BACKEND:-vulkan}"
export REMOTE_RENDER_TEST_SCREENSHOT="$test_root/fullscreen.png"
timeout 55 "$@" >"$test_root/test.log" 2>&1 || result=$?
cat "$test_root/test.log"
if test "${result:-0}" -ne 0; then tail -60 "$test_root/compositor.log"; fi
exit "${result:-0}"
