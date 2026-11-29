import itertools
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET


SCRIPT = Path(__file__).with_name("configure-profiles.py")
SOURCE = """<?xml version="1.0"?>
<!-- vendor copyright -->
<!DOCTYPE MediaSettings [<!ELEMENT MediaSettings ANY>]>
<MediaSettings>
    <CamcorderProfiles cameraId="0">
        <EncoderProfile quality="720p " fileFormat="mp4" duration="60"/>
        <ImageEncoding quality="95"/>
    </CamcorderProfiles>
    <CamcorderProfiles cameraId="1">
        <EncoderProfile quality="720p" fileFormat="mp4" duration="60"/>
        <ImageDecoding memCap="20000000"/>
    </CamcorderProfiles>
    <CamcorderProfiles cameraId="2"/>
    <VideoEncoderCap name="h264" enabled="true" minFrameRate="15" maxFrameRate="30"/>
    <AudioEncoderCap name="aac" enabled="true" maxBitRate="128000"/>
</MediaSettings>
"""


class CameraProfileTest(unittest.TestCase):
    def test_public_ids_qualities_and_rates(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp, "vendor.xml")
            output = Path(tmp, "profiles.xml")
            source.write_text(SOURCE)
            for fhd, uhd, front_fhd in itertools.product((False, True), repeat=3):
                with self.subTest(fhd=fhd, uhd=uhd, front_fhd=front_fhd):
                    args = [sys.executable, str(SCRIPT), str(source), str(output)]
                    if fhd:
                        args.append("--fhd")
                    if uhd:
                        args.append("--uhd")
                    if front_fhd:
                        args.append("--front-fhd")
                    subprocess.run(args, check=True)
                    media = ET.parse(output).getroot()
                    cameras = media.findall("CamcorderProfiles")
                    self.assertEqual([c.get("cameraId") for c in cameras], ["0", "1"])
                    rear, front = cameras
                    native = (1280, 960, 15)
                    fhd_mode = (1920, 1080, 30)
                    uhd_mode = (3840, 2160, 30)
                    high = native
                    if fhd:
                        high = fhd_mode
                    if uhd:
                        high = uhd_mode
                    expected_rear = {"low": native, "high": high,
                                     "timelapselow": native, "timelapsehigh": high}
                    if fhd:
                        expected_rear["1080p"] = fhd_mode
                    if uhd:
                        expected_rear["2160p"] = uhd_mode
                    sd = (640, 480, 15)
                    expected_front = {"low": sd, "high": native, "480p": sd,
                                      "timelapselow": sd, "timelapsehigh": native}
                    if front_fhd:
                        expected_front.update({"1080p": fhd_mode, "high": fhd_mode, "timelapsehigh": fhd_mode})
                    for camera, expected in ((rear, expected_rear), (front, expected_front)):
                        profiles = camera.findall("EncoderProfile")
                        self.assertEqual(len(profiles), len(expected))
                        for p in profiles:
                            video = p.find("Video")
                            mode = tuple(int(video.get(a)) for a in ("width", "height", "frameRate"))
                            self.assertEqual(mode, expected[p.get("quality")])
                            # The Android 13 native parser reads these attributes in order.
                            self.assertEqual(list(p.attrib), ["quality", "fileFormat", "duration"])
                            self.assertEqual(list(video.attrib), ["codec", "bitRate", "width", "height", "frameRate"])
                            self.assertEqual(video.get("codec"), "h264")
                            self.assertEqual(p.find("Audio").get("codec"), "aac")
                    self.assertEqual(rear.find("ImageEncoding").get("quality"), "95")
                    self.assertEqual(front.find("ImageDecoding").get("memCap"), "20000000")
                    self.assertEqual(media.find("AudioEncoderCap").get("maxBitRate"), "128000")
                    self.assertIn("vendor copyright", output.read_text())
                    self.assertNotIn("<!DOCTYPE", output.read_text())


if __name__ == "__main__":
    unittest.main()
