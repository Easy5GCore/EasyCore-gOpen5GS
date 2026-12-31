"""Compatibility import for scripts using the upstream module name."""

if __package__:
    from .EasyCore import EasyCore as Open5GS
else:
    from EasyCore import EasyCore as Open5GS
