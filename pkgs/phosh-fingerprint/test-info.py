"""Exercise the actual lockscreen info layout without running a shell or a player."""

import sys
import xml.etree.ElementTree as ET

info = ET.parse(sys.argv[1]).find(".//object[@id='box_info']")
for parent in info.iter():
    for child in list(parent):
        if child.tag == "signal" or "bind-source" in child.attrib:
            parent.remove(child)
info.find(".//object[@id='media_player']").set("class", "GtkBox")
root = ET.Element("interface")
root.append(info)
ET.ElementTree(root).write(sys.argv[2], encoding="utf-8")
