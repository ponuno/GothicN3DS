"""Check that a story log actually used the Polish voice recordings and audio output."""
import re
import sys
from pathlib import Path


def check(log):
    errors = []
    archive = re.search(r"start: external audio archives=(\d+)", log)
    if not archive or int(archive.group(1)) < 1:
        errors.append("external audio archives were not linked")
    if "unable to load archive:" in log and "Speech" in log:
        errors.append("speech archive failed to mount")
    if "unable to load speech" in log:
        errors.append("speech WAV failed to load")
    voices = re.findall(r"runtime\.dialog voice key=(\S+) ms=(\d+)", log)
    expected = ["DIA_Jorn_Q101_Hello_" + suffix for suffix in
                ("01_01", "15_02", "01_03", "15_04", "01_05", "01_06")]
    print("dialog voices:", len(voices), "first:", [v[0] for v in voices[:6]])
    if [v[0] for v in voices] != expected:
        errors.append("unexpected dialog voice keys")
    if any(int(ms) <= 0 for _, ms in voices):
        errors.append("dialog voice has zero length")
    started = re.search(r"effects started=(\d+) nonSilentBuffers=(\d+)", log)
    print("audio output:", started.groups() if started else "missing")
    if not started or int(started.group(1)) <= 0 or int(started.group(2)) <= 0:
        errors.append("no audio reached the SDL mixer")
    if "--music" in sys.argv:
        tracks = re.findall(r"music playing=(\S+) rate=(\d+)", log)
        buffers = re.search(r"music nonSilentBuffers=(\d+) underruns=(\d+)", log)
        print("music:", tracks, "buffers/underruns:", buffers.groups() if buffers else "missing")
        if not tracks or not buffers or int(buffers[1]) == 0:
            errors.append("no music reached the SDL mixer")
        if buffers and int(buffers[2]) != 0:
            errors.append("music buffer underrun")
        if re.search(r"music (?:missing|decode error|read error)=", log):
            errors.append("music track unavailable")
    return errors


if __name__ == "__main__":
    text = Path(sys.argv[1]).read_text(encoding="utf-8", errors="replace")
    errors = check(text)
    for e in errors:
        print(e)
    if not errors:
        print("audio ok")
    sys.exit(bool(errors))
