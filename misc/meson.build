# Copyright (C) 2019 by Sukchan Lee <acetcom@gmail.com>

# This file is part of Open5GS.

# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU Affero General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.

conf_data = configuration_data()

conf_data.set('bindir', bindir)
conf_data.set('sysconfdir', sysconfdir)
conf_data.set('libdir', libdir)
conf_data.set('localstatedir', localstatedir)

subdir('db')

if host_system == 'linux'
    install_data('easycore-perfcheck',
        install_dir : bindir,
        install_mode : 'rwxr-xr-x')
    install_data(
        'trusted-lan/relay.py',
        'trusted-lan/policy.py',
        'trusted-lan/firewall.py',
        'trusted-lan/discovery.py',
        install_dir : join_paths(libdir, 'trusted-lan'))
endif
