#!/usr/bin/env python3
import os
from pathlib import Path
import platform
import subprocess
import sys
import tempfile
import time
from xml.etree import ElementTree as ET


def run(app, directory):
    env = {**os.environ, "HOME": str(directory)}
    candidate = directory / ".vst3" / "Slow Test.vst3"
    binary = candidate / "Contents" / (platform.machine() + "-linux") / "Slow Test.so"
    binary.parent.mkdir(parents=True)
    subprocess.run(
        [os.environ.get("CXX", "g++"), "-shared", "-fPIC", "-x", "c++", "-", "-o", binary],
        input=b'''#include <unistd.h>
extern "C" void* GetPluginFactory() { usleep(1200000); return nullptr; }
''',
        check=True,
    )

    listing = ET.Element("KNOWNPLUGINS")
    for index, name in enumerate(("Zulu", "bravo", "Alpha", "Missing"), start=1):
        plugin = directory / (name + ".vst3")
        if name != "Missing":
            plugin.touch()
        ET.SubElement(listing, "PLUGIN", name=name, format="VST3", file=str(plugin), uniqueId=str(index))
    ET.ElementTree(listing).write(directory / "input.xml")

    command = [app, "--shared-reverb-scan-worker", directory]
    with subprocess.Popen(command, env=env) as worker:
        try:
            deadline = time.monotonic() + 15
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
            assert worker.wait(timeout=15) == 0
        finally:
            if worker.poll() is None:
                worker.kill()

    result = ET.parse(directory / "result.xml").getroot()
    assert result.tag == "KNOWNPLUGINS"
    assert [plugin.attrib["name"] for plugin in result.findall("PLUGIN")] == ["Alpha", "bravo", "Zulu"]
    assert not (directory / "scan.txt").read_bytes().decode("utf-16").strip()
    print("Plugin scan published progress before loading, sorted results and removed the missing plugin.")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="sonoroom scan test ") as path:
        run(Path(sys.argv[1]).resolve(), Path(path))
