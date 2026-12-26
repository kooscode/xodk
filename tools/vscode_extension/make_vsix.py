#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""Packages XODK's VS Code extension as a .vsix (a zip VS Code installs with `code --install-extension FILE`), without
vsce: the manifest files VS Code reads, and under extension/ the package.json, the compiled JavaScript, the SDK's xodk
tool (so the extension needs no SDK for its console actions), its pictures (media/), the README and the licence.

usage: make_vsix.py SOURCE_FOLDER COMPILED_FOLDER XODK_TOOL LICENCE OUT.vsix
Entries are sorted and carry a fixed time, so the same input always gives the same file."""
import json
import pathlib
import sys
import zipfile
from xml.sax.saxutils import escape

FIXED_TIME = (2026, 1, 1, 0, 0, 0)

CONTENT_TYPES = """<?xml version="1.0" encoding="utf-8"?>
<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
<Default Extension=".json" ContentType="application/json"/>
<Default Extension=".js" ContentType="application/javascript"/>
<Default Extension=".py" ContentType="text/x-python"/>
<Default Extension=".md" ContentType="text/markdown"/>
<Default Extension=".txt" ContentType="text/plain"/>
<Default Extension=".png" ContentType="image/png"/>
<Default Extension=".vsixmanifest" ContentType="text/xml"/>
</Types>
"""


def manifest(package):
    return f"""<?xml version="1.0" encoding="utf-8"?>
<PackageManifest Version="2.0.0" xmlns="http://schemas.microsoft.com/developer/vsx-schema/2011" xmlns:d="http://schemas.microsoft.com/developer/vsx-schema-design/2011">
<Metadata>
<Identity Language="en-US" Id="{escape(package['name'])}" Version="{escape(package['version'])}" Publisher="{escape(package['publisher'])}"/>
<DisplayName>{escape(package['displayName'])}</DisplayName>
<Description xml:space="preserve">{escape(package['description'])}</Description>
<Categories>{escape(','.join(package['categories']))}</Categories>
<GalleryFlags>Public</GalleryFlags>
<Properties>
<Property Id="Microsoft.VisualStudio.Code.Engine" Value="{escape(package['engines']['vscode'])}"/>
<Property Id="Microsoft.VisualStudio.Code.ExtensionDependencies" Value="{escape(','.join(package.get('extensionDependencies', [])))}"/>
<Property Id="Microsoft.VisualStudio.Code.ExtensionKind" Value="workspace"/>
</Properties>
<License>extension/LICENSE.txt</License>
</Metadata>
<Installation><InstallationTarget Id="Microsoft.VisualStudio.Code"/></Installation>
<Dependencies/>
<Assets>
<Asset Type="Microsoft.VisualStudio.Code.Manifest" Path="extension/package.json" Addressable="true"/>
<Asset Type="Microsoft.VisualStudio.Services.Content.Details" Path="extension/README.md" Addressable="true"/>
<Asset Type="Microsoft.VisualStudio.Services.Content.License" Path="extension/LICENSE.txt" Addressable="true"/>
</Assets>
</PackageManifest>
"""


def add(archive, name, data):
    entry = zipfile.ZipInfo(name, FIXED_TIME)
    entry.compress_type = zipfile.ZIP_DEFLATED
    entry.external_attr = 0o644 << 16
    archive.writestr(entry, data)


def main():
    if len(sys.argv) != 6:
        sys.exit(__doc__.split("\n\n")[1])
    source, compiled, tool, licence, out = (pathlib.Path(argument) for argument in sys.argv[1:])
    package = json.loads((source / "package.json").read_text(encoding="utf-8"))
    package.pop("devDependencies", None)
    package.pop("scripts", None)
    files = {"extension/package.json": json.dumps(package, indent=4, ensure_ascii=False).encode("utf-8") + b"\n",
             "extension/README.md": (source / "README.md").read_bytes(),
             "extension/LICENSE.txt": licence.read_bytes(),
             "extension/tool/xodk.py": tool.read_bytes(),
             # The tool loads its isonator command from beside it.
             "extension/tool/isonator.py": (tool.parent / "isonator.py").read_bytes()}
    for script in sorted(compiled.glob("*.js")):
        files[f"extension/out/{script.name}"] = script.read_bytes()
    for picture in sorted((source / "media").glob("*.png")):
        files[f"extension/media/{picture.name}"] = picture.read_bytes()
    temporary = out.with_suffix(".part")
    with zipfile.ZipFile(temporary, "w") as archive:
        add(archive, "[Content_Types].xml", CONTENT_TYPES)
        add(archive, "extension.vsixmanifest", manifest(package))
        for name in sorted(files):
            add(archive, name, files[name])
    temporary.replace(out)
    print(f"{out} ({len(files)} files)")


if __name__ == "__main__":
    main()
