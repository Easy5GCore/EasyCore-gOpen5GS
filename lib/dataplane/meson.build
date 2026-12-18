# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Native forwarding helpers shared by the UPF and SGW-U: reuseport GTP-U
# socket groups, forwarding threads with an update barrier and SPSC ring
# indexes. Linked statically into each daemon, so packaging is unchanged.

libdataplane_sources = files('''
    glbx-dataplane.h
    dataplane-limits.h
    pool.h
    ring.h
    socket-group.h

    pool.c
    socket-group.c
'''.split())

libdataplane_inc = include_directories('.')

libdataplane = static_library('glbxdataplane',
    sources : libdataplane_sources,
    c_args : '-DGLBX_DP_COMPILATION',
    include_directories : [libdataplane_inc, libinc],
    dependencies : libgtp_dep,
    install : false)

libdataplane_dep = declare_dependency(
    link_with : libdataplane,
    include_directories : [libdataplane_inc, libinc],
    dependencies : libgtp_dep)
