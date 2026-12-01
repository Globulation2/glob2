"""Create the macOS disk image: Glob2.app beside an Applications link in a laid-out Finder window.

The layout (background, icon places, window size, volume icon) is a .DS_Store that
dmgbuild writes without driving Finder. platforms/macos/README.md describes it.
"""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unicodedata

ASSETS = Path(__file__).resolve().parents[1] / 'platforms/macos'
VOLUME = 'Glob2'
APPLICATIONS = 'Applications'

# The window's content in points; places are icon centres measured from its top left.
# platforms/macos/dmg/render_background.py draws the background from these numbers.
CONTENT_SIZE = (660, 400)
TITLE_BAR = 28
ICON_SIZE = 128
LABEL_SIZE = 13
APP_PLACE = (170, 230)
APPLICATIONS_PLACE = (490, 230)

# What Finder needs beside the application to draw that window and the volume's icon.
LAYOUT_FILES = ('.DS_Store', '.background.tiff', '.VolumeIcon.icns')


def layout(app):
    """The dmgbuild settings of the image holding app."""
    width, height = CONTENT_SIZE
    return {
        'format': 'UDZO',
        'filesystem': 'HFS+',
        'files': [str(app)],
        'symlinks': {APPLICATIONS: '/Applications'},
        'icon': str(ASSETS / 'Glob2.icns'),
        # dmgbuild joins background.png and background@2x.png into one HiDPI image.
        'background': str(ASSETS / 'dmg/background.png'),
        'window_rect': ((200, 120), (width, height + TITLE_BAR)),
        'default_view': 'icon-view',
        'show_toolbar': False,
        'show_status_bar': False,
        'show_pathbar': False,
        'show_sidebar': False,
        'arrange_by': None,
        'icon_size': ICON_SIZE,
        'text_size': LABEL_SIZE,
        'icon_locations': {app.name: APP_PLACE, APPLICATIONS: APPLICATIONS_PLACE},
    }


def inventory(root):
    """Every path under root with its link target or file size, to compare a copy with its source."""
    found = []
    for folder, folders, files in os.walk(root):
        for name in folders + files:
            path = Path(folder, name)
            kind = os.readlink(path) if path.is_symlink() else path.stat().st_size if path.is_file() else None
            # HFS+ returns decomposed names whatever the source volume stored.
            found.append((unicodedata.normalize('NFC', str(path.relative_to(root))), kind))
    return sorted(found)


def verify(image, app):
    """Fail unless the finished image holds the whole application and its window layout."""
    with tempfile.TemporaryDirectory(prefix='glob2-dmg-verify-') as temporary:
        mount = Path(temporary)
        subprocess.run(['hdiutil', 'attach', str(image), '-mountpoint', str(mount), '-readonly', '-nobrowse'], check=True)
        try:
            missing = [name for name in LAYOUT_FILES if not (mount / name).is_file()]
            if missing:
                raise ValueError(f'{image.name} lacks {", ".join(missing)}')
            link = mount / APPLICATIONS
            if not link.is_symlink() or os.readlink(link) != '/Applications':
                raise ValueError(f'{image.name} has no link to /Applications')
            if inventory(mount / app.name) != inventory(app):
                raise ValueError(f'{image.name} does not hold a complete copy of {app.name}')
        finally:
            if subprocess.run(['hdiutil', 'detach', str(mount)]).returncode:
                subprocess.run(['hdiutil', 'detach', str(mount), '-force'], check=True)


def create_plain(image, app):
    """The application and the Applications link in Finder's default window."""
    with tempfile.TemporaryDirectory(prefix='glob2-dmg-', dir=image.parent) as temporary:
        stage = Path(temporary)
        shutil.copytree(app, stage / app.name, symlinks=True)
        (stage / APPLICATIONS).symlink_to('/Applications')
        subprocess.run(['hdiutil', 'create', '-srcfolder', str(stage), '-volname', VOLUME,
                        '-format', 'UDZO', str(image)], check=True)


def layout_tool():
    """dmgbuild, from platforms/macos/dmg/requirements.txt; ImportError without it."""
    import dmgbuild
    return dmgbuild


def create_dmg(image, app, require_layout=False):
    """Write image, a compressed disk image to install app (Glob2.app) from.

    Released images pass require_layout. A local package build without dmgbuild still
    gets the application and the Applications link, in Finder's default window.
    """
    image, app = Path(image).resolve(), Path(app)
    image.parent.mkdir(parents=True, exist_ok=True)
    image.unlink(missing_ok=True)
    try:
        tool = layout_tool()
    except ImportError:
        if require_layout:
            raise
        print(f'dmgbuild is not installed, so {image.name} opens in a plain window; '
              f'install {ASSETS / "dmg/requirements.txt"} for the release layout.', file=sys.stderr)
        return create_plain(image, app)
    tool.build_dmg(str(image), VOLUME, settings=layout(app))
    # dmgbuild does not check that its copy of the application succeeded.
    verify(image, app)
