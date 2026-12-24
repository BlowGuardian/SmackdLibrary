# tools/make_gp4.py
# Python 3 / GP4 project generator / Host build / OpenOrbis PkgTool.Core target
import argparse
import datetime
from xml.sax.saxutils import quoteattr


def build_tree(paths):
    root = {}
    for p in paths:
        node = root
        for part in p.split("/")[:-1]:
            node = node.setdefault(part, {})
    return root


def emit_tree(node, depth, out):
    for name in sorted(node):
        pad = "\t" * depth
        if node[name]:
            out.append("%s<dir targ_name=%s>" % (pad, quoteattr(name)))
            emit_tree(node[name], depth + 1, out)
            out.append("%s</dir>" % pad)
        else:
            out.append("%s<dir targ_name=%s />" % (pad, quoteattr(name)))


def main():
    ap = argparse.ArgumentParser(description="Generate PS4 GP4 project with full nested directory tree.")
    ap.add_argument("--out", required=True)
    ap.add_argument("--content-id", required=True)
    ap.add_argument("files", nargs="+")
    args = ap.parse_args()

    files = sorted(set(f.replace("\\", "/") for f in args.files))
    ts = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%d %H:%M:%S")

    lines = [
        '<?xml version="1.0"?>',
        '<psproject xmlns:xsd="http://www.w3.org/2001/XMLSchema" '
        'xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" fmt="gp4" version="1000">',
        "\t<volume>",
        "\t\t<volume_type>pkg_ps4_app</volume_type>",
        "\t\t<volume_id>PS4VOLUME</volume_id>",
        "\t\t<volume_ts>%s</volume_ts>" % ts,
        '\t\t<package content_id=%s passcode="00000000000000000000000000000000"' % quoteattr(args.content_id),
        '\t\t\tstorage_type="digital50" app_type="full" />',
        '\t\t<chunk_info chunk_count="1" scenario_count="1">',
        "\t\t\t<chunks>",
        '\t\t\t\t<chunk id="0" layer_no="0" label="Chunk #0" />',
        "\t\t\t</chunks>",
        '\t\t\t<scenarios default_id="0">',
        '\t\t\t\t<scenario id="0" type="sp" initial_chunk_count="1" label="Scenario #0">0</scenario>',
        "\t\t\t</scenarios>",
        "\t\t</chunk_info>",
        "\t</volume>",
        '\t<files img_no="0">',
    ]
    for f in files:
        lines.append("\t\t<file targ_path=%s orig_path=%s />" % (quoteattr(f), quoteattr(f)))
    lines.append("\t</files>")
    lines.append("\t<rootdir>")
    emit_tree(build_tree(files), 2, lines)
    lines.append("\t</rootdir>")
    lines.append("</psproject>")

    with open(args.out, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
