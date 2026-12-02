#!/bin/sh
# Copyright (C) 2015 The XD Company Ltd.
# SPDX-License-Identifier: Apache-2.0

# Builds this sub-project alone in the shared mode of XD's build folder (see
# `bh_template_app`); `--static` builds it in `qt_static` mode instead, so its
# tests link the static libraries.

# Gets the absolute path of this script's directory.
cd "${0%[/\\]*}" > /dev/null 2>&1
ROOT=$(pwd)
XD_DIR=$(cd ../../.. && pwd)

BH_ROOT=$ROOT
BH_SCRIPT_NAME=build.sh
. "$XD_DIR/tools/build-handler.sh"

BH_XD_BUILD_FILTER='^src/(3rdparty/pcre/pcre|tools/(bootstrap/bootstrap|moc/moc|rcc/rcc)|corelib/corelib)\.pro$'
BH_TEST_ROOT="$XD_DIR/tests/auto/tools/moc/moc.pro"
BH_TEST_STATIC=1

# Builds in XD's own build folder, where XD's builds put this sub-project (see
# bh_xd_module_build_dir), and shows XD's folder as the build folder.
bh_hook args-parsed <<'}'
    BUILD_DIR=$(bh_xd_module_build_dir) || exit 1
    if [ "$BH_RUN_TESTS" -gt 0 ]; then
        BH_XD_BUILD_FILTER='^src/(3rdparty/pcre/pcre|tools/(bootstrap/bootstrap|moc/moc|rcc/rcc)|corelib/corelib|testlib/testlib|network/network|remote/remote|dbus/dbus)\.pro$'
    fi
}
bh_hook_add display-build-dir bh_xd_build_dir

bh_template_app "$ROOT/moc.pro" "$@"
