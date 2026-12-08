#!/usr/bin/env python3
"""Generates what's needed for the icons in Icons.plist.

usage: gen_icons.py plist <output>: the part of Info.plist that lists them, as a header
       gen_icons.py images <output directory>: the sizes that Apple recommends
"""
import os
import plistlib
import subprocess
import sys

ICONS = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'Icons')
# name, end of the file name, pixels
IPHONE = [('60x60', '@2x', 120), ('60x60', '@3x', 180)]
IPAD = [('76x76', '@2x~ipad', 152), ('83.5x83.5', '@2x~ipad', 167)]

with open(os.path.join(ICONS, 'Icons.plist'), 'rb') as f:
    icons = [name for name in plistlib.load(f) if name != '']

def alternate_icons(sizes):
    result = '<key>CFBundleAlternateIcons</key><dict>'
    for icon in icons:
        # The original is there for any other sizes
        files = [icon + size for size in dict.fromkeys(size for size, _, _ in sizes)] + [icon]
        files = ''.join(f'<string>{file}</string>' for file in files)
        result += f'<key>{icon}</key><dict><key>CFBundleIconFiles</key><array>{files}</array></dict>'
    return result + '</dict>'

mode, output = sys.argv[1:]
if mode == 'plist':
    with open(output, 'w') as f:
        f.write('#define ICON_STUFF </string>'
                f'<key>CFBundleIcons</key><dict>{alternate_icons(IPHONE)}</dict>'
                f'<key>CFBundleIcons~ipad</key><dict>{alternate_icons(IPAD)}</dict>'
                '<key>IconsEnd</key><string>')
elif mode == 'images':
    for icon in icons:
        for size, suffix, pixels in IPHONE + IPAD:
            subprocess.run(['sips', '-z', str(pixels), str(pixels), os.path.join(ICONS, icon + '.png'),
                            '--out', os.path.join(output, icon + size + suffix + '.png')],
                           check=True, stdout=subprocess.DEVNULL)
else:
    sys.exit(__doc__)
