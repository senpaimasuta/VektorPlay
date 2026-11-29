"""Fill a Qt .ts file with Turkish translations from tr_dict.TR and report coverage."""
import sys
import xml.etree.ElementTree as ET

sys.path.insert(0, __import__("os").path.dirname(__file__))
from vektorplay_tr_dict import TR  # noqa: E402

path = sys.argv[1]
tree = ET.parse(path)
root = tree.getroot()
root.set("language", "tr_TR")
total = done = 0
missing = set()
for msg in root.iter("message"):
    src = msg.find("source").text or ""
    tr = msg.find("translation")
    total += 1
    if src in TR and TR[src] != src:
        forms = tr.findall("numerusform")
        if msg.get("numerus") == "yes":
            if not forms:
                forms = [ET.SubElement(tr, "numerusform")]
            for f in forms:
                f.text = TR[src]
        else:
            tr.text = TR[src]
        tr.attrib.pop("type", None)
        done += 1
    else:
        missing.add(src)
tree.write(path, encoding="utf-8", xml_declaration=True)
unused = set(TR) - {m.find("source").text or "" for m in root.iter("message")}
print(f"translated {done}/{total}")
print("dict entries not found in sources:", sorted(unused))
