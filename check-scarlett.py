#!/usr/bin/env python3
"""Scarlett 2i2 Gen 4 routing and signal checks. No audio files."""
from array import array
import json
import math
import os
from pathlib import Path
import re
import subprocess
import sys

REPORT = Path(__file__).resolve().parent / "build" / "scarlett-check.txt"


def report(text):
    print(text, flush=True)
    with REPORT.open("a") as out:
        print(text, file=out)


def query(*args):
    try:
        return subprocess.check_output(args, stderr=subprocess.PIPE, text=True, timeout=4,
                                       env=dict(os.environ, LC_ALL="C"))
    except (OSError, subprocess.SubprocessError) as exc:
        report(f"{args[0]} unavailable: {getattr(exc, 'stderr', '') or exc}")
        return ""


def sources():
    raw = query("pactl", "-f", "json", "list", "sources")
    try:
        nodes = json.loads(raw or "[]")
    except ValueError:
        report("Cannot read the desktop source list.")
        return []
    return [node for node in nodes if not node["name"].endswith(".monitor")
            and "scarlett" in (node["name"] + node.get("description", "")).lower()
            and "2i2" in (node["name"] + node.get("description", "")).lower()]


def levels(data, channels):
    samples = array("i", data)
    if sys.byteorder != "little":
        samples.byteswap()
    return [max(map(abs, samples[i::channels]), default=0) / 2**31
            for i in range(channels)]


def db(peak):
    return f"{20*math.log10(peak):.1f} dBFS" if peak else "silent"


def measure(label, command, channels):
    report(f"\n{label}: mute the strings for 2 seconds…")
    # Read quarter-second windows. No sample data is written to the report.
    size = 48000 * channels
    quiet = [0.] * channels
    peaks = [0.] * channels
    hits = [0] * channels
    try:
        with subprocess.Popen(["timeout", "12", *command], stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE) as proc:
            try:
                for step in range(28):
                    if step == 8:
                        report("PLAY NOW — repeat notes for 5 seconds.")
                    data = proc.stdout.read(size)
                    if len(data) != size:
                        error = proc.stderr.read().decode(errors="replace").strip()
                        report(f"{label} unavailable: {error or 'stream stopped early'}")
                        return None
                    current = levels(data, channels)
                    for i, level in enumerate(current):
                        if step < 8:
                            quiet[i] = max(quiet[i], level)
                        else:
                            peaks[i] = max(peaks[i], level)
                            if level > max(0.0001, quiet[i]*4):
                                hits[i] += 1
                    if step % 4 == 3:
                        report(f"{step//4+1}s  " + " | ".join(map(db, current)))
            finally:
                proc.terminate()
    except OSError as exc:
        report(str(exc))
        return None
    report("STOP playing.")
    for i in range(channels):
        report(f"{label} input {i+1}: quiet {db(quiet[i])}, playing {db(peaks[i])}, "
               f"active windows {hits[i]}/20")
    best = max(range(channels), key=peaks.__getitem__)
    if hits[best] >= 2 and all(i == best or peaks[i]*2 < peaks[best] for i in range(channels)):
        report(f"{label}: strongest response on input {best+1}.")
    elif not any(peaks):
        report(f"{label}: all channels digitally silent.")
    else:
        report(f"{label}: no single clear channel.")
    return peaks


def read_route(card, channel):
    control = f"name='PCM {channel:02d} Capture Enum'"
    raw = query("amixer", "-c", card, "cget", control)
    choices = dict(re.findall(r"Item #(\d+) '([^']+)'", raw))
    value = re.search(r": values=(\d+)", raw)
    if not value or value[1] not in choices:
        raise RuntimeError(f"Cannot read USB {channel} routing.")
    return choices[value[1]], {name: number for number, name in choices.items()}


def change_route(card, channel, name):
    current, options = read_route(card, channel)
    if current == name:
        return
    if name not in options:
        raise RuntimeError(f"USB {channel} does not support {name}.")
    query("amixer", "-c", card, "cset", f"name='PCM {channel:02d} Capture Enum'", options[name])
    if read_route(card, channel)[0] != name:
        raise RuntimeError(f"Could not set USB {channel} to {name}.")


def compare(card):
    import signal
    import threading
    original = {}
    changed = []
    stopped = threading.Event()

    def meter():
        # The driver's meter array is device-specific. Keep indices unlabelled.
        while not stopped.wait(0.25):
            raw = query("amixer", "-c", card, "cget", "name='Level Meter'")
            found = re.search(r": values=([0-9,]+)", raw)
            if not found:
                return
            with REPORT.open("a") as out:
                print("Device meter:", found[1], file=out)

    def interrupt(*_):
        raise KeyboardInterrupt

    worker = threading.Thread(target=meter, daemon=True)
    old_term = signal.signal(signal.SIGTERM, interrupt)
    old_hup = signal.signal(signal.SIGHUP, interrupt)
    try:
        for channel in (3, 4):
            original[channel], options = read_route(card, channel)
            if f"Analogue {channel-2}" not in options:
                raise RuntimeError("Direct analogue routing unavailable.")
            report(f"Original USB {channel}: {original[channel]}")
        report("Temporary comparison: USB 1/2 unchanged, USB 3/4 direct analogue 1/2.")
        for channel in (3, 4):
            changed.append(channel)
            change_route(card, channel, f"Analogue {channel-2}")
        worker.start()
        peaks = usb_measure(card)
        if peaks and not any(peaks):
            report("Both routes returned zeros. A DSP bypass did not resolve the silence.")
        elif peaks and any(peaks[2:]) and not any(peaks[:2]):
            report("Only the direct route delivered samples. Check the level changes above.")
    except (KeyboardInterrupt, RuntimeError) as exc:
        report(str(exc) or "Comparison interrupted.")
    finally:
        stopped.set()
        for channel in reversed(changed):
            try:
                change_route(card, channel, original[channel])
                report(f"Restored USB {channel}: {original[channel]}")
            except RuntimeError as exc:
                report(f"RESTORE FAILED: {exc} Restore USB {channel} to {original[channel]} manually.")
        if worker.is_alive():
            worker.join(timeout=5)
        signal.signal(signal.SIGTERM, old_term)
        signal.signal(signal.SIGHUP, old_hup)


def usb_measure(card):
    return measure("USB", ["arecord", "-q", "-D", f"hw:{card},0", "-t", "raw",
                           "-f", "S32_LE", "-r", "48000", "-c", "4", "-d", "7"], 4)


def scarlett_cards():
    cards = []
    for path in Path("/proc/asound").glob("card[0-9]*/usbid"):
        try:
            if path.read_text().strip().lower() == "1235:8219":
                cards.append(path.parent.name[4:])
        except OSError:
            continue  # A USB device vanished during enumeration.
    return cards


def attachment(card):
    """The ALSA card number can be reused after a USB disconnect."""
    folder = Path(f"/proc/asound/card{card}")
    if (folder / "usbid").read_text().strip().lower() != "1235:8219":
        raise RuntimeError("Scarlett disconnected.")
    return card, (folder / "usbbus").read_text().strip()


def scarlett_serial(card):
    # Only compare locally. A replug can give the same interface a new bus address.
    try:
        interface = Path(f"/sys/class/sound/card{card}/device").resolve(strict=True)
        return (interface.parent / "serial").read_text().strip()
    except OSError:
        return ""


class DirectRoute:
    """Manage opt-in routing for the desktop app and the --scarlett launcher."""
    target = "Analogue 1"

    def __init__(self):
        self.active = None
        self.original = None
        self.applied = False
        self.originals = {}
        self.warning = None

    def sync(self):
        try:
            cards = scarlett_cards()
            if len(cards) != 1:
                raise RuntimeError("Waiting for one Scarlett 2i2 Gen 4.")
            card = cards[0]
            device = attachment(card)
            if device == self.active and self.applied and self.warning is None:
                return
            original, options = read_route(card, 3)
            serial = scarlett_serial(card)
            if self.target not in options or attachment(card) != device:
                raise RuntimeError("Waiting for direct analogue routing.")
            if device != self.active:
                if serial:
                    if original == self.target:
                        original = self.originals.get(serial, original)
                    self.originals[serial] = original
                report(f"Scarlett 2i2 Gen 4 • ALSA card {card} • Original USB 3: {original}")
                self.active = device
                self.original = original
                self.applied = False
            change_route(card, 3, self.target)
            self.applied = True
            self.warning = None
            report("Scarlett guitar jack 1 -> USB input 3. Close Resonance to restore routing.")
        except (OSError, RuntimeError) as exc:
            if self.warning != str(exc):
                self.warning = str(exc)
                report(self.warning)

    def restore(self):
        if self.active is None or self.original == self.target:
            return
        card = self.active[0]
        try:
            if attachment(card) != self.active:
                raise RuntimeError("Original Scarlett disconnected.")
            if read_route(card, 3)[0] == self.target:
                change_route(card, 3, self.original)
                report(f"Restored USB 3: {self.original}")
            else:
                report("USB 3 changed externally. Leaving the newer route in place.")
        except (OSError, RuntimeError) as exc:
            report(f"RESTORE FAILED: {exc} Check USB 3 and restore {self.original} manually.")


def play_direct():
    """Allow the app to start before the interface is plugged in."""
    import signal

    route = DirectRoute()
    child = None

    def stop(*_):
        if child is not None:
            child.terminate()
        else:
            raise KeyboardInterrupt

    handlers = {sig: signal.signal(sig, stop) for sig in
                (signal.SIGHUP, signal.SIGINT, signal.SIGTERM)}
    try:
        route.sync()
        child = subprocess.Popen(["pw-jack", "./build/resonance"],
                                 env=dict(os.environ, RESONANCE_SCARLETT_DIRECT="1"))
        while True:
            try:
                return child.wait(timeout=0.6)
            except subprocess.TimeoutExpired:
                route.sync()
    finally:
        for sig, handler in handlers.items():
            signal.signal(sig, handler)
        route.restore()


def watch_direct():
    """The desktop app owns the write end of stdin. EOF restores the mixer."""
    import select
    route = DirectRoute()
    last_status = None
    try:
        while True:
            route.sync()
            status = route.warning or ("ready" if route.applied else "Waiting for Scarlett input.")
            if status != last_status:
                print("ROUTE " + status, flush=True)
                last_status = status
            if select.select([sys.stdin], [], [], 0.6)[0] and not sys.stdin.buffer.read(1):
                return
    finally:
        route.restore()


def main():
    global REPORT
    if sys.argv[1:] == ["--watch"]:
        cache = Path(os.environ.get("XDG_CACHE_HOME") or Path.home() / ".cache")
        REPORT = cache / "Resonance" / "scarlett-session.txt"
        REPORT.parent.mkdir(exist_ok=True, parents=True)
        REPORT.write_text("")
        watch_direct()
        return
    if sys.argv[1:] not in ([], ["--compare"], ["--play"]):
        sys.exit("Usage: ./check-scarlett.py [--compare | --play]")
    comparing = "--compare" in sys.argv
    if comparing:
        REPORT = REPORT.with_name("scarlett-compare.txt")
    if "--play" in sys.argv:
        REPORT = REPORT.with_name("scarlett-session.txt")
    REPORT.parent.mkdir(exist_ok=True)
    REPORT.write_text("")
    if "--play" in sys.argv:
        try:
            sys.exit(play_direct())
        except OSError as exc:
            sys.exit(str(exc))
    cards = scarlett_cards()
    if len(cards) != 1:
        report(f"Expected one Scarlett 2i2 Gen 4, found {len(cards)}.")
        sys.exit(1)
    card = cards[0]
    report(f"Scarlett 2i2 Gen 4 • ALSA card {card} • 1235:8219")
    mixer = query("amixer", "-c", card, "contents")
    for group in re.split(r"(?m)^numid=", mixer):
        name = re.search(r"name='([^']+)'", group)
        value = re.search(r": values=(.*)", group)
        if name and value and re.match(r"(PCM 0\d|DSP Input|Line In [12] (Gain|Level)|Sync Status|USB Internal Validity)", name[1]):
            choices = dict(re.findall(r"Item #(\d+) '([^']+)'", group))
            report(f"{name[1]}: {choices.get(value[1], value[1])}")
    if comparing:
        compare(card)
        return
    nodes = sources()
    for node in nodes:
        vols = [v.get("value_percent") for v in node.get("volume", {}).values()]
        report(f"Desktop source {node['index']} {node.get('description')}: "
               f"mute={node.get('mute')}, volume={vols}, map={node.get('channel_map')}")
        if node.get("mute"):
            report(f"Source muted. To unmute this source: pactl set-source-mute {node['index']} 0")
    hardware = usb_measure(card)
    if len(nodes) != 1:
        report(f"Found {len(nodes)} matching desktop sources. Skipping desktop check.")
        return
    node = nodes[0]
    mapping = node.get("channel_map", "").replace(" ", "")
    if not mapping:
        report("Desktop channel map missing.")
        return
    desktop = measure("Desktop", ["parec", "--raw", "--device="+node["name"],
                      "--format=s32le", "--rate=48000", "--latency-msec=40",
                      "--channel-map="+mapping, "--channels="+str(len(mapping.split(",")))],
                      len(mapping.split(",")))
    if hardware and any(hardware) and desktop and not any(desktop):
        report("USB has signal but the desktop stream is silent. Check source mute, volume and profile.")
    if desktop and any(desktop):
        report("Desktop audio samples received. Compare the playing levels with Find input.")


if __name__ == "__main__":
    if "--play" not in sys.argv:
        os.environ["LC_ALL"] = "C"
    main()
