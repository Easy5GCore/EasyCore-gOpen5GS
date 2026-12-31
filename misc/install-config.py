"""Install generated configuration once, including into a staged root."""

import os
from pathlib import Path
import shutil
import sys
import tempfile


def main():
    source = Path(sys.argv[1])
    directory = Path(sys.argv[2])
    destdir = os.environ.get('DESTDIR')
    if destdir:
        directory = Path(destdir) / directory.relative_to(directory.anchor)
    directory.mkdir(parents=True, exist_ok=True)
    target = directory / source.name
    if os.path.lexists(target):
        return

    with tempfile.TemporaryDirectory(prefix='.easycore-install-', dir=directory) as work:
        copy = Path(work) / source.name
        shutil.copy(source, copy)
        try:
            os.link(copy, target)
        except FileExistsError:
            # Another installer or an administrator supplied the configuration.
            pass


if __name__ == '__main__':
    main()
