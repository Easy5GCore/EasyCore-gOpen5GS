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

systemd_conf_in = '''
    easycore-mmed.service
    easycore-sgwcd.service
    easycore-smfd.service
    easycore-amfd.service
    easycore-sgwud.service
    easycore-upfd.service
    easycore-hssd.service
    easycore-pcrfd.service
    easycore-nrfd.service
    easycore-scpd.service
    easycore-seppd.service
    easycore-ausfd.service
    easycore-udmd.service
    easycore-pcfd.service
    easycore-nssfd.service
    easycore-bsfd.service
    easycore-udrd.service
    easycore-eird.service
'''.split()

if host_system == 'linux'
    systemd_conf_in += ['easycore-trusted-land.service']
endif

foreach file : systemd_conf_in
    configure_file(
            input : file + '.in',
            output : file,
            configuration : conf_data)
endforeach

systemd_conf = '''
    99-easycore.netdev
    99-easycore.network
'''.split()

foreach file : systemd_conf
    configure_file(
            input : file,
            output : file,
            configuration : conf_data)
endforeach
