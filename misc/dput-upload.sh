#!/bin/sh

for arg in "$@"; do
  if [ "$arg" = "-h" ]; then
    echo "Usage: ./misc/dput-upload.sh DPUT_TARGET"
    echo ""
    echo "  Provide an authorized EasyCore-gOpen5GS package destination."
    echo ""
    echo "  This script uploads a source package using dput."
    echo ""
    echo "  This script must be called from the base directory of the repository, and"
    echo "  requires utilites from these packages: git-buildpackage dput git"
    echo ""
    exit
  fi
done

if [ ! -x /usr/bin/dpkg-parsechangelog ]; then
  echo "Missing the dpkg-parsechangelog utility from the dpkg-dev package"
  exit 1
fi

if [ ! -f debian/changelog ]; then
  echo "This script must be called from the base directory of the package"
  exit 1
fi

if [ ! -d .git ]; then
  echo "This script only works from within a repository"
  exit 1
fi

if [ ! -x /usr/bin/gbp ]; then
  echo "Missing git-buildpackage"
  exit 1
fi

PACKAGE=$(dpkg-parsechangelog | sed -n 's/^Source: //p')
DT="$(date +%Y%m%d)+git$(git rev-parse --short HEAD)"
TOP=$(pwd)

PROJECT=${1:?Provide the authorized EasyCore-gOpen5GS dput target}

DEB_SRC=$TOP/build/deb-src
DEB_DIR=$DEB_SRC/$PACKAGE

build_package() {
  if [ ! -d $DEB_DIR ]; then
    mkdir -p $DEB_DIR
  fi

  git describe --tags --always > .tarball-version
  gbp buildpackage -S -d \
    --git-ignore-branch --git-ignore-new "--git-export-dir=$DEB_DIR" \
    --git-postexport='cp $GBP_GIT_DIR/../.tarball-version $GBP_TMP_DIR/'
  rm -f .tarball-version

  cd $DEB_DIR
  dput "$PROJECT" *_source.changes

  rm "$DEB_DIR/"*
  rmdir "$DEB_DIR/"
  rmdir "$DEB_SRC/"

  cd $TOP
}

build_package
echo "${1-snapshot} versions of $DT"
