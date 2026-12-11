#!/usr/bin/env python3
"""Makes the "always light" and "always dark" copies of each icon.

For every NAME.icon in this folder, writes NAME-light.icon, whose dark version
is the same as its light one, and NAME-dark.icon, whose light version is the
same as its dark one. Settings -> App Icon uses them. Run it again after
changing an icon in Icon Composer, then add any new names to
ASSETCATALOG_COMPILER_ALTERNATE_APPICON_NAMES in app/App.xcconfig.

usage: python3 app/Icons/variants.py
"""
import copy
import json
import os
import shutil

HERE = os.path.dirname(os.path.abspath(__file__))
VARIANTS = ('light', 'dark')


def is_dark(spec):
    return spec.get('appearance') == 'dark'


def pin(node, mode):
    """Make every fill in this part of icon.json the same in light and dark mode."""
    if isinstance(node, list):
        for item in node:
            pin(item, mode)
        return
    if not isinstance(node, dict):
        return
    for key, value in node.items():
        if key != 'fill-specializations':
            pin(value, mode)
            continue
        light = [spec for spec in value if not spec.get('appearance')]
        dark = [spec for spec in value if is_dark(spec)]
        others = [spec for spec in value if spec.get('appearance') and not is_dark(spec)]
        if mode == 'light':
            # Without a dark version, iOS would make its own darker one
            keep = light[0]['value'] if light else None
        else:
            keep = dark[0]['value'] if dark else (light[0]['value'] if light else None)
        if keep is None:
            # Only a dark color: the layer's own color from its SVG is the light one
            node[key] = others
            continue
        node[key] = [{'value': copy.deepcopy(keep)},
                     {'appearance': 'dark', 'value': copy.deepcopy(keep)}] + others


def main():
    bases = sorted(name[:-len('.icon')] for name in os.listdir(HERE)
                   if name.endswith('.icon') and not name[:-len('.icon')].endswith(tuple('-' + v for v in VARIANTS)))
    for base in bases:
        source = os.path.join(HERE, base + '.icon')
        with open(os.path.join(source, 'icon.json')) as f:
            icon = json.load(f)
        for mode in VARIANTS:
            target = os.path.join(HERE, f'{base}-{mode}.icon')
            shutil.rmtree(target, ignore_errors=True)
            shutil.copytree(source, target, ignore=shutil.ignore_patterns('.DS_Store'))
            variant = copy.deepcopy(icon)
            pin(variant, mode)
            with open(os.path.join(target, 'icon.json'), 'w') as f:
                json.dump(variant, f, indent=2)
                f.write('\n')
    print(' '.join(f'{base}-{mode}' for base in bases for mode in VARIANTS))


if __name__ == '__main__':
    main()
