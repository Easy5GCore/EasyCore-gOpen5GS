if host_system == 'linux' and not meson.is_cross_build() and get_option('install_host_configuration')
    meson.add_install_script('/bin/sh',
        join_paths(meson.current_source_dir(), 'apply-forwarding.sh'),
        '--install-source', join_paths(meson.current_source_dir(), '90-easycore-forwarding.conf'),
        join_paths(meson.current_build_dir(), '..', 'systemd'),
        join_paths(localstatedir, 'log', 'easycore'))
endif
