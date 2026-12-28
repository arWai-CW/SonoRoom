#!/usr/bin/env python3
import os
from pathlib import Path
import platform
import subprocess
import sys
import tempfile
import time
from xml.etree import ElementTree as ET


MACOS_INFO_PLIST = """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleDevelopmentRegion</key>
  <string>English</string>
  <key>CFBundleExecutable</key>
  <string>Slow Test</string>
  <key>CFBundleIdentifier</key>
  <string>com.arwai.sonoroom.test.slow-vst3</string>
  <key>CFBundleInfoDictionaryVersion</key>
  <string>6.0</string>
  <key>CFBundleName</key>
  <string>Slow Test</string>
  <key>CFBundlePackageType</key>
  <string>BNDL</string>
  <key>CFBundleVersion</key>
  <string>1.0.0</string>
</dict>
</plist>
"""


def build_slow_vst3_fixture(directory):
    is_macos = platform.system() == "Darwin"
    if is_macos:
        candidate = directory / "Library" / "Audio" / "Plug-Ins" / "VST3" / "Slow Test.vst3"
        contents = candidate / "Contents"
        binary = contents / "MacOS" / "Slow Test"
        binary.parent.mkdir(parents=True)
        (contents / "Info.plist").write_text(MACOS_INFO_PLIST, encoding="utf-8")
        compiler = os.environ.get("CXX", "clang++")
        compile_cmd = [compiler, "-bundle", "-x", "c++", "-", "-o", binary]
        source = b'''#include <unistd.h>
extern "C" bool bundleEntry(void*) { return true; }
extern "C" bool bundleExit() { return true; }
extern "C" void* GetPluginFactory() { usleep(1200000); return nullptr; }
'''
    else:
        candidate = directory / ".vst3" / "Slow Test.vst3"
        binary = candidate / "Contents" / (platform.machine() + "-linux") / "Slow Test.so"
        binary.parent.mkdir(parents=True)
        compiler = os.environ.get("CXX", "g++")
        compile_cmd = [compiler, "-shared", "-fPIC", "-x", "c++", "-", "-o", binary]
        source = b'''#include <unistd.h>
extern "C" void* GetPluginFactory() { usleep(1200000); return nullptr; }
'''

    subprocess.run(compile_cmd, input=source, check=True)
    return candidate


def run(app, directory):
    is_macos = platform.system() == "Darwin"
    candidate = build_slow_vst3_fixture(directory)
    env = {**os.environ, "HOME": str(directory)}
    if is_macos:
        # NSHomeDirectory() on macOS ignores HOME, so point JUCE's VST3 scanner
        # at the temporary fixture directory via VST3_PATH.
        env["VST3_PATH"] = str(candidate.parent)

    listing = ET.Element("KNOWNPLUGINS")
    for index, name in enumerate(("Zulu", "bravo", "Alpha", "Missing"), start=1):
        plugin = directory / (name + ".vst3")
        if name != "Missing":
            plugin.touch()
        ET.SubElement(listing, "PLUGIN", name=name, format="VST3", file=str(plugin), uniqueId=str(index))
    ET.ElementTree(listing).write(directory / "input.xml")

    timeout_seconds = 60 if is_macos else 15
    command = [app, "--shared-reverb-scan-worker", directory]
    with subprocess.Popen(command, env=env) as worker:
        try:
            deadline = time.monotonic() + timeout_seconds
            while worker.poll() is None and time.monotonic() < deadline:
                progress_file = directory / "progress.xml"
                if progress_file.exists():
                    progress = ET.parse(progress_file).getroot()
                    if progress.attrib["name"] == candidate.name:
                        assert 0 <= float(progress.attrib["fraction"]) < 1
                        assert not (directory / "result.xml").exists()
                        break
                time.sleep(0.025)
            else:
                raise AssertionError("no progress published while the slow VST3 was loading")
            assert worker.wait(timeout=timeout_seconds) == 0
        finally:
            if worker.poll() is None:
                worker.kill()

    result = ET.parse(directory / "result.xml").getroot()
    assert result.tag == "KNOWNPLUGINS"
    plugins = result.findall("PLUGIN")
    if is_macos:
        # macOS also scans built-in Apple AudioUnits; verify our seeded VST3 entries
        # were sorted and the missing plugin was pruned.
        vst3_names = [plugin.attrib["name"] for plugin in plugins if plugin.attrib.get("format") == "VST3"]
        assert vst3_names == ["Alpha", "bravo", "Zulu"]
        assert "Missing" not in [plugin.attrib["name"] for plugin in plugins]
    else:
        assert [plugin.attrib["name"] for plugin in plugins] == ["Alpha", "bravo", "Zulu"]
    assert not (directory / "scan.txt").read_bytes().decode("utf-16").strip()
    print("Plugin scan published progress before loading, sorted results and removed the missing plugin.")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="sonoroom scan test ") as path:
        run(Path(sys.argv[1]).resolve(), Path(path))
