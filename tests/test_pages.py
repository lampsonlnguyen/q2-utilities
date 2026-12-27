#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Weather's pages as Q2 Pod asks for them: the host build serves Q2SPOT/1 on its socket under a
scratch WEATHER_ROOT holding a cached forecast, and each level's reply is checked row by row.

    python3 tests/test_pages.py build/host/q2-weather
"""
import os
import socket
import subprocess
import sys
import tempfile
import signal
import shutil
from pathlib import Path
import time

STATE = """Q2W2
0|1|Westminster|51.500000|-0.140000|1|22|45|1|1795000000
""" + "".join(f"0|1|2026-11-{21 + d}|{24 - d}|{14 - d}|{10 * d}|{c}\n"
              for d, c in enumerate((1, 3, 61, 0, 80, 71, 95))) + """1|1|Ho Chi Minh City|10.820000|106.630000|1|31|78|3|1795000000
""" + "".join(f"1|1|2026-11-{21 + d}|32|25|{60 + d}|{c}\n"
              for d, c in enumerate((3, 80, 80, 95, 2, 61, 1)))


def ask(sock, *args, req=[0]):
    req[0] += 1
    esc = lambda v: v.replace("%", "%25").replace("\t", "%09").replace("\n", "%0A")
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.connect(sock)
    s.sendall(("Q2SPOT/1\n" + "\t".join([str(req[0])] + [esc(a) for a in args]) + "\n").encode())
    s.shutdown(socket.SHUT_WR)
    data = b""
    while chunk := s.recv(65536):
        data += chunk
    s.close()
    lines = data.decode().split("\n")
    assert lines[0] == "Q2SPOT/1", lines[0]
    head = lines[1].split("\t")
    assert head[0] == str(req[0]) and len(head) == 4, head
    unesc = lambda v: v.replace("%09", "\t").replace("%0A", "\n").replace("%0D", "\r").replace(
        "%25", "%")
    rows = [[unesc(f) for f in l.split("\t")] for l in lines[2:] if l]
    assert all(len(r) == 6 for r in rows), rows
    assert len(rows) <= 50
    return head[1], head[2], rows


def wifi_blame(binary):
    """A Saved City with no weather yet and config.ini's WIFI=0 (the switch's saved setting, which
    Smart Wi-Fi never writes): with wlan0 up, Wi-Fi isn't blamed; with it down, it is."""
    root = tempfile.mkdtemp(prefix="q2-weather-")
    for d in ("mnt/mmc/.utilities/weather", "mnt/data", "tmp", "sys/class/net/wlan0"):
        os.makedirs(f"{root}/{d}")
    lines = STATE.splitlines(True)
    lines[9] = "1|1|Westminster, California, United States|33.759000|-117.993000|0|0|0|0|0\n"
    lines[10:17] = ["1|0|-|0|0|0|0\n" for _ in range(7)]
    open(f"{root}/mnt/mmc/.utilities/weather/state", "w").write("".join(lines))
    open(f"{root}/mnt/data/config.ini", "w").write("[SYSSET]\nWIFI=0\n")
    operstate = f"{root}/sys/class/net/wlan0/operstate"
    sock = f"{root}/tmp/q2-weather.browse.sock"
    env = dict(os.environ, WEATHER_ROOT=root, WEATHER_NO_NET="1", TZ="UTC")
    log = Path(root) / "build/weather.log"
    log.parent.mkdir()
    for state, want in (("up\n", "Couldn't reach the weather service"),
                        ("down\n", "Turn on Wi-Fi to get the weather")):
        open(operstate, "w").write(state)
        app = subprocess.Popen([os.path.abspath(binary)], env=env, cwd=root)
        try:
            for _ in range(100):
                if os.path.exists(sock):
                    break
                time.sleep(0.05)
            time.sleep(0.3)
            rows = ask(sock, "menu")[2]
            assert rows[2][2] == "Westminster, California, United States", rows[2]
            assert rows[2][3] == "Saved City \u00b7 " + want, (state, rows[2][3])
        finally:
            app.terminate()
            assert app.wait(timeout=5) == 0, app.returncode
    assert log.read_bytes().count(b"Weather worker started") == 2


def main(binary):
    root = tempfile.mkdtemp(prefix="q2-weather-")
    os.makedirs(f"{root}/mnt/mmc/.utilities/weather")
    os.makedirs(f"{root}/mnt/data")
    os.makedirs(f"{root}/tmp")
    open(f"{root}/mnt/mmc/.utilities/weather/state", "w").write(STATE)
    open(f"{root}/mnt/data/config.ini", "w").write("[SYSSET]\nWIFI=1\n")
    open(f"{root}/tmp/q2-addon.caps", "w").write("playlist progress pages art field fieldtext\n")
    sock = f"{root}/tmp/q2-weather.browse.sock"
    env = dict(os.environ, WEATHER_ROOT=root, WEATHER_NO_NET="1", TZ="UTC")
    # HOST writes diagnostics under its working directory. Start with a nearly full old log.
    log = Path(root) / "build/weather.log"
    log.parent.mkdir()
    log.write_bytes(b"x" * 65530)
    app = subprocess.Popen([os.path.abspath(binary)], env=env, cwd=root)
    try:
        for _ in range(100):
            if os.path.exists(sock):
                break
            time.sleep(0.05)
        time.sleep(0.3)  # the first update fails at once with no network

        st, msg, rows = ask(sock, "menu")
        assert st == "ok"
        assert [r[0] for r in rows] == ["search", "list", "list", "list"], rows
        assert rows[1][1:3] == ["location", "Westminster"], rows[1]
        assert rows[1][3] == "My Location · 22° Mostly clear", rows[1][3]
        assert rows[2][2] == "Ho Chi Minh City" and rows[2][3].startswith("Saved City"), rows[2]
        assert rows[3][1:3] == ["settings", "Settings"]

        st, msg, rows = ask(sock, "location", rows[1][4])
        assert st == "ok"
        assert rows[0][0] == "info" and rows[0][2] == "22° Mostly clear", rows[0]
        assert rows[0][3] == "H 24°  L 14° · Humidity 45%", rows[0][3]
        days = rows[1:8]
        assert [d[2] for d in days[:2]] == ["Saturday 21", "Sunday 22"], days
        assert days[2][2] == "Monday 23", days[2][2]
        assert days[2][3] == "Rain · 22° / 12° · Rain 20%", days[2][3]
        assert rows[8][:2] == ["action", "refresh"], rows[8]

        st, msg, rows = ask(sock, "settings")
        assert msg == "refresh"
        assert rows[0][1:4] == ["units", "Temperature", "Celsius"], rows[0]
        # Force the rename to fail after the temporary file has been written.
        units = Path(root) / "mnt/mmc/.utilities/weather/units"
        temp = units.with_name("units.tmp")
        units.mkdir()
        assert ask(sock, "units") == ("ok", "Couldn't save temperature units", [])
        assert not temp.exists() and ask(sock, "settings")[2][0][3] == "Celsius"
        units.rmdir()
        assert ask(sock, "units") == ("ok", "", [])
        st, msg, rows = ask(sock, "settings")
        assert rows[0][3] == "Fahrenheit"
        assert units.read_bytes() == b"1"
        # A later open failure must leave the last committed choice in place.
        temp.mkdir()
        assert ask(sock, "units") == ("ok", "Couldn't save temperature units", [])
        assert units.read_bytes() == b"1" and ask(sock, "settings")[2][0][3] == "Fahrenheit"
        temp.rmdir()
        st, msg, rows = ask(sock, "menu")
        assert "72°" in rows[1][3], rows[1][3]

        st, msg, rows = ask(sock, "cities", "1")
        assert rows[0][:2] == ["field", "cities"] and rows[0][4] == "1", rows[0]

        assert ask(sock, "nonsense")[0] == "unsupported"
        diagnostics = log.read_bytes()
        assert len(diagnostics) <= 65536 and b"Weather worker started" in diagnostics
        assert b"Browse request" not in diagnostics and b"Browse reply" not in diagnostics
    finally:
        app.terminate()
        assert app.wait(timeout=5) == 0, app.returncode
    wifi_blame(binary)
    migration(binary)
    print("Weather card app pages passed")


def migration(binary):
    with tempfile.TemporaryDirectory() as root:
        old = Path(root) / "mnt/mmc/.weather"
        new = Path(root) / "mnt/mmc/.utilities/weather"
        old.mkdir(parents=True)
        new.mkdir(parents=True)
        (Path(root) / "tmp").mkdir()
        (old / "state").write_text(STATE)
        (old / "units").write_text("1")
        (old / "manual-home").write_text("1")
        sock = f"{root}/tmp/q2-weather.browse.sock"
        env = dict(os.environ, WEATHER_ROOT=root, WEATHER_NO_NET="1", TZ="UTC")
        for i in range(2):
            app = subprocess.Popen([binary], env=env)
            try:
                for _ in range(100):
                    if os.path.exists(sock):
                        break
                    time.sleep(0.05)
                rows = ask(sock, "menu")[2]
                assert rows[1][2] == "Westminster"
                assert "72°" in rows[1][3]
                assert (new / ".migrated").exists()
                assert (old / "manual-home").exists()
                if i == 0:
                    assert (new / "manual-home").exists()
                    ask(sock, "autohome")
                assert not (new / "manual-home").exists()
            finally:
                app.terminate()
                assert app.wait(timeout=5) == 0, app.returncode


def firmware_ask(sock, *args):
    # Q2 Pod stores native list and action operations in char[16].
    status, message, rows = ask(sock, args[0].encode()[:15].decode(), *args[1:])
    for row in rows:
        if row[0] in ("list", "action", "field", "sort", "screen"):
            assert len(row[1].encode()) <= 15, row
    return status, message, rows


def damaged(menu_binary, helper_binary):
    """One broken line in the file with the cities: Weather leaves it alone, and has both cities once it is repaired."""
    with tempfile.TemporaryDirectory(prefix="q2-util-") as root:
        state = Path(root) / "mnt/mmc/.utilities/weather/state"
        state.parent.mkdir(parents=True)
        (Path(root) / "tmp").mkdir()
        (Path(root) / "build").mkdir()
        broken = STATE.replace("1|1|Ho Chi Minh City|10.82", "1|1|Ho Chi Minh City|x.82")
        state.write_text(broken)
        state.with_name("manual-home").write_text("1")
        sock = f"{root}/tmp/q2-utilities.browse.sock"
        env = dict(os.environ, WEATHER_ROOT=root, WEATHER_HELPER=os.path.abspath(helper_binary), WEATHER_NO_NET="1", TZ="UTC")
        app = subprocess.Popen([os.path.abspath(menu_binary)], env=env, cwd=root)

        def cities(wanted):
            for _ in range(100):
                rows = os.path.exists(sock) and firmware_ask(sock, "wx-settings")[2]
                shown = [row[3] for row in rows or [] if row[2] in ("Home City", "Saved City")]
                if shown == wanted:
                    return
                time.sleep(0.05)
            raise AssertionError(shown)
        try:
            cities(["Not Loaded"] * 2)
            for _ in range(2):
                assert firmware_ask(sock, "wx-refresh")[0] == "ok"
                time.sleep(0.3)  # it fails at once with no network
                cities(["Not Loaded"] * 2)
                assert state.read_text() == broken
            state.write_text(STATE)
            assert firmware_ask(sock, "wx-refresh")[0] == "ok"
            cities(["Westminster", "Ho Chi Minh City"])
        finally:
            app.terminate()
            assert app.wait(timeout=5) == 0, app.returncode


def integration(menu_binary, helper_binary):
    # Exercise the actual Utilities menu, the actual proxy, and production
    # namespaced weather operations, not just the legacy host page server.
    with tempfile.TemporaryDirectory(prefix="q2-util-") as root:
        base = Path(root)
        data = base / "mnt/mmc/.utilities/weather"
        data.mkdir(parents=True)
        (base / "tmp").mkdir()
        (data / "state").write_text(STATE)
        helper = base / "weather-helper"
        shutil.copy2(helper_binary, helper)
        sock = f"{root}/tmp/q2-utilities.browse.sock"
        env = dict(os.environ, WEATHER_ROOT=root, WEATHER_HELPER=str(helper),
                   WEATHER_NO_NET="1", TZ="UTC")
        log = base / "build/weather.log"
        log.parent.mkdir()
        app = subprocess.Popen([os.path.abspath(menu_binary)], env=env, cwd=root)
        try:
            for _ in range(100):
                if os.path.exists(sock):
                    break
                time.sleep(0.05)
            assert any(r[:3] == ["list", "weather", "Weather"] for r in firmware_ask(sock, "menu")[2])
            st, message, rows = firmware_ask(sock, "clear")
            assert st == "ok" and not message, message  # asks: nothing is cleared by opening the page
            assert [row[:4] for row in rows] == [["info", "", "Timer Ringtone", "None"]], rows
            st, _, rows = firmware_ask(sock, "weather")
            assert st == "ok", (st, rows)
            assert rows[0][:3] == ["list", "wx-cities", "Find a City"], rows
            assert rows[1][1:3] == ["wx-location", "Westminster"], rows
            assert rows[1][4] == "0", rows
            assert rows[-1][:3] == ["action", "wx-refresh", "Update Now"], rows
            st, _, days = firmware_ask(sock, rows[1][1], rows[1][4])
            assert st == "ok" and len(days) == 9, days
            assert days[0][2] == "22° Mostly clear"
            assert days[8][1] == "wx-refresh"
            assert firmware_ask(sock, "wx-settings")[2][0][1] == "wx-units"
            assert firmware_ask(sock, "wx-units")[0] == "ok"
            assert firmware_ask(sock, "wx-settings")[2][0][3] == "Fahrenheit"
            assert firmware_ask(sock, "wx-cities", "1")[2][0][1] == "wx-cities"
            # The card comes out while the settings are open: no search for the place is promised, and the city
            # chosen by hand is still there with the card. Then the same press does what it says.
            (data / "manual-home").write_text("1")
            data.rename(data.with_name("away"))
            assert [row[1] for row in firmware_ask(sock, "wx-settings")[2][:3]] == ["wx-units", "wx-cities", "wx-autohome"]
            assert firmware_ask(sock, "wx-autohome")[1] == "Couldn't change the Home City"
            data.with_name("away").rename(data)
            assert (data / "manual-home").exists()
            assert firmware_ask(sock, "wx-settings")[2][1][3] == "Westminster"
            assert firmware_ask(sock, "wx-autohome")[1] == "Finding your location"
            assert not (data / "manual-home").exists()
            assert firmware_ask(sock, "wx-settings")[2][1][3] == "Automatic, from your Wi-Fi"
            diagnostics = log.read_bytes()
            assert b"Weather worker started" in diagnostics
            assert b"request received" not in diagnostics and b"reply sent" not in diagnostics
            # A worker that hangs, with no room for another connection: the menu service, which rings the
            # timer's alarm too, says so soon instead of trying for a minute.
            worker = int(Path(f"/proc/{app.pid}/task/{app.pid}/children").read_text())
            os.kill(worker, signal.SIGSTOP)
            waiting = []
            try:
                while len(waiting) < 50:
                    waiting.append(socket.socket(socket.AF_UNIX, socket.SOCK_STREAM))
                    waiting[-1].setblocking(False)
                    if waiting[-1].connect_ex(f"{root}/tmp/q2-utilities-weather.browse.sock"):
                        break
                assert len(waiting) < 50
                begin = time.monotonic()
                assert firmware_ask(sock, "weather")[0] == "error"
                assert time.monotonic() - begin < 5, time.monotonic() - begin
            finally:
                for one in waiting:
                    one.close()
                os.kill(worker, signal.SIGCONT)
            assert firmware_ask(sock, "weather")[0] == "ok"
            log.write_bytes(b"x" * 65536)
            # Remove executable, kill the worker, and verify the parent
            # handles both an abnormal exit and a failed restart.
            children = Path(f"/proc/{app.pid}/task/{app.pid}/children")
            pids = children.read_text().split()
            assert len(pids) == 1, pids
            helper.unlink()
            os.kill(int(pids[0]), signal.SIGKILL)
            for _ in range(100):
                if not children.read_text().strip():
                    break
                time.sleep(0.05)
            assert firmware_ask(sock, "weather")[0] == "error"
            diagnostics = log.read_bytes()
            assert len(diagnostics) <= 65536 and b"no complete Weather reply" in diagnostics
            assert firmware_ask(sock, "menu")[0] == "ok" and app.poll() is None
            shutil.copy2(helper_binary, helper)
            assert firmware_ask(sock, "weather")[0] == "ok"
            assert firmware_ask(sock, "wx-settings")[2][0][3] == "Fahrenheit"
        finally:
            app.terminate()
            assert app.wait(timeout=5) == 0, app.returncode
        assert b"exited (1)" not in log.read_bytes()  # nor did a Weather program of its own end with a sanitizer's report
        # The start script could not copy the files of the app's old folder: every page says so, nothing
        # is started that could save, and the service ends, so that Q2 Pod's Retry copies again.
        (data / "state").unlink()
        for op in ("menu", "timer", "weather"):
            app = subprocess.Popen([os.path.abspath(menu_binary)], env={**env, "Q2_IMPORT_FAILED": "1"}, cwd=root)
            try:
                for _ in range(100):
                    if os.path.exists(sock):
                        break
                    time.sleep(0.05)
                assert firmware_ask(sock, op) == ("error", "Cannot copy your old data - card full?", []), op
                assert app.wait(timeout=5) == 0 and not os.path.exists(sock)
                assert not list(data.glob("state*")), op
            finally:
                if app.poll() is None:
                    app.kill()
                    app.wait()
    print("Utilities Weather routing, persistence and worker crash recovery passed")


if __name__ == "__main__":
    main(sys.argv[1])
    if len(sys.argv) == 4:
        integration(sys.argv[2], sys.argv[3])
        damaged(sys.argv[2], sys.argv[3])
