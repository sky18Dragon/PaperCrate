from __future__ import annotations

import ctypes
import ctypes.util
import ipaddress
import logging
import socket
import subprocess
from dataclasses import dataclass
from typing import Any

log = logging.getLogger("papercrate.network")

_EXCLUDED_IFACE_PREFIXES = ("lo", "utun", "awdl", "llw", "bridge", "gif", "stf", "anpi", "ap")


def is_usable_lan_ip(ip: str) -> bool:
    try:
        addr = ipaddress.IPv4Address(ip)
    except ipaddress.AddressValueError:
        return False
    if addr.is_loopback or addr.is_link_local or addr.is_multicast or addr.is_unspecified:
        return False
    if addr in ipaddress.IPv4Network("198.18.0.0/15"):
        return False
    return True


def _is_excluded_iface(name: str) -> bool:
    return any(name.startswith(prefix) for prefix in _EXCLUDED_IFACE_PREFIXES)


def _get_default_route_iface() -> str | None:
    try:
        res = subprocess.run(
            ["/sbin/route", "-n", "get", "default"],
            capture_output=True,
            text=True,
            timeout=1.0,
            check=False,
        )
        for line in res.stdout.splitlines():
            stripped = line.strip()
            if stripped.startswith("interface:"):
                iface = stripped.split(":", 1)[1].strip()
                if iface:
                    return iface
    except Exception:
        pass
    return None


def _list_ipv4_via_getifaddrs() -> list[tuple[str, str]]:
    """Enumerate IPv4 interfaces directly via libc getifaddrs without spawning subprocesses."""
    libc_path = ctypes.util.find_library("c")
    if not libc_path:
        return []
    libc = ctypes.CDLL(libc_path)

    class _SockAddr(ctypes.Structure):
        _fields_ = [
            ("sa_len", ctypes.c_uint8),
            ("sa_family", ctypes.c_uint8),
            ("sa_data", ctypes.c_char * 14),
        ]

    class _SockAddrIn(ctypes.Structure):
        _fields_ = [
            ("sin_len", ctypes.c_uint8),
            ("sin_family", ctypes.c_uint8),
            ("sin_port", ctypes.c_uint16),
            ("sin_addr", ctypes.c_uint8 * 4),
            ("sin_zero", ctypes.c_char * 8),
        ]

    class _IfAddrs(ctypes.Structure):
        pass

    _IfAddrs._fields_ = [
        ("ifa_next", ctypes.POINTER(_IfAddrs)),
        ("ifa_name", ctypes.c_char_p),
        ("ifa_flags", ctypes.c_uint),
        ("ifa_addr", ctypes.POINTER(_SockAddr)),
        ("ifa_netmask", ctypes.POINTER(_SockAddr)),
        ("ifa_dstaddr", ctypes.POINTER(_SockAddr)),
        ("ifa_data", ctypes.c_void_p),
    ]

    libc.getifaddrs.argtypes = [ctypes.POINTER(ctypes.POINTER(_IfAddrs))]
    libc.getifaddrs.restype = ctypes.c_int
    libc.freeifaddrs.argtypes = [ctypes.POINTER(_IfAddrs)]

    ifap = ctypes.POINTER(_IfAddrs)()
    if libc.getifaddrs(ctypes.byref(ifap)) != 0:
        return []

    results: list[tuple[str, str]] = []
    seen: set[tuple[str, str]] = set()
    try:
        ptr = ifap
        while bool(ptr):
            node = ptr.contents
            if node.ifa_addr and node.ifa_name:
                sa = node.ifa_addr.contents
                if sa.sa_family == socket.AF_INET:
                    sa_in = ctypes.cast(node.ifa_addr, ctypes.POINTER(_SockAddrIn)).contents
                    ip = socket.inet_ntop(socket.AF_INET, bytes(sa_in.sin_addr))
                    name = node.ifa_name.decode("utf-8", errors="ignore")
                    if (name, ip) not in seen:
                        seen.add((name, ip))
                        results.append((name, ip))
            ptr = node.ifa_next
    finally:
        libc.freeifaddrs(ifap)
    return results


def _get_iface_ipv4_ipconfig(iface: str) -> str | None:
    try:
        res = subprocess.run(
            ["/usr/sbin/ipconfig", "getifaddr", iface],
            capture_output=True,
            text=True,
            timeout=1.0,
            check=False,
        )
        ip = res.stdout.strip()
        if is_usable_lan_ip(ip):
            return ip
    except Exception:
        pass
    return None


def list_lan_interfaces() -> list[dict[str, Any]]:
    """Return usable IPv4 LAN interfaces (Wi-Fi, Ethernet, USB adapters, etc.)."""
    default_iface = _get_default_route_iface()
    raw_pairs = _list_ipv4_via_getifaddrs()
    if not raw_pairs:
        for idx in range(16):
            iface = f"en{idx}"
            ip = _get_iface_ipv4_ipconfig(iface)
            if ip:
                raw_pairs.append((iface, ip))

    interfaces: list[dict[str, Any]] = []
    for name, ip in raw_pairs:
        if _is_excluded_iface(name):
            continue
        if not is_usable_lan_ip(ip):
            continue
        interfaces.append(
            {
                "name": name,
                "ip": ip,
                "is_default": name == default_iface,
            }
        )

    interfaces.sort(key=lambda x: (not x["is_default"], 0 if x["name"].startswith("en") else 1, x["name"]))
    return interfaces


def resolve_lan_ip(preferred_iface: str = "auto", advertise_ip: str = "") -> str:
    """Resolve best LAN IPv4 address supporting Wi-Fi, Ethernet, USB adapters, and VPN tolerance."""
    manual = advertise_ip.strip()
    if manual and is_usable_lan_ip(manual):
        return manual

    interfaces = list_lan_interfaces()
    if preferred_iface and preferred_iface != "auto":
        for item in interfaces:
            if item["name"] == preferred_iface:
                return item["ip"]

    for item in interfaces:
        if item["is_default"]:
            return item["ip"]

    if interfaces:
        return interfaces[0]["ip"]

    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("10.255.255.255", 1))
        ip = s.getsockname()[0]
        s.close()
        if is_usable_lan_ip(ip):
            return ip
    except Exception:
        pass
    return "127.0.0.1"


@dataclass
class MdnsStatus:
    registered: bool = False
    service_name: str = ""
    advertised_ip: str = ""
    port: int = 8787
    error: str = ""


class MdnsManager:
    """Manages _papercrate._tcp.local. registration and dynamic re-registration on IP changes."""

    def __init__(self, port: int = 8787) -> None:
        self.port = port
        self._zc: Any = None
        self._info: Any = None
        self.status = MdnsStatus(port=port)

    def register(self, ip: str, port: int | None = None) -> MdnsStatus:
        if port is not None:
            self.port = port
        self.unregister()

        if not is_usable_lan_ip(ip):
            self.status = MdnsStatus(
                registered=False,
                service_name="",
                advertised_ip=ip,
                port=self.port,
                error="No usable LAN IPv4 address available",
            )
            return self.status

        try:
            from zeroconf import NonUniqueNameException, ServiceInfo, Zeroconf

            raw_host = socket.gethostname().split(".")[0] or "Mac"
            safe_host = "".join(ch if (ch.isalnum() or ch in "-_") else "-" for ch in raw_host).strip("-") or "Mac"
            zc = Zeroconf()
            last_err = ""
            for suffix in ("", "-2", "-3", "-4"):
                name = f"PaperCrate-{safe_host}{suffix}._papercrate._tcp.local."
                info = ServiceInfo(
                    "_papercrate._tcp.local.",
                    name,
                    addresses=[socket.inet_aton(ip)],
                    port=self.port,
                    properties={b"ver": b"1", b"proto": b"ws+http"},
                )
                try:
                    zc.register_service(info)
                    self._zc = zc
                    self._info = info
                    self.status = MdnsStatus(
                        registered=True,
                        service_name=name,
                        advertised_ip=ip,
                        port=self.port,
                        error="",
                    )
                    log.info("Registered mDNS %s -> %s:%d", name, ip, self.port)
                    return self.status
                except NonUniqueNameException as exc:
                    last_err = str(exc)
                    continue
            try:
                zc.close()
            except Exception:
                pass
            self.status = MdnsStatus(
                registered=False,
                advertised_ip=ip,
                port=self.port,
                error=last_err or "mDNS name collision",
            )
        except Exception as exc:
            self.status = MdnsStatus(
                registered=False,
                advertised_ip=ip,
                port=self.port,
                error=str(exc),
            )
            log.warning("mDNS registration failed for %s:%d (%s)", ip, self.port, exc)
        return self.status

    def ensure_registered(self, ip: str) -> MdnsStatus:
        if self.status.registered and self.status.advertised_ip == ip:
            return self.status
        return self.register(ip, self.port)

    def unregister(self) -> None:
        zc = self._zc
        info = self._info
        self._zc = None
        self._info = None
        if zc and info:
            try:
                zc.unregister_service(info)
            except Exception:
                pass
            try:
                zc.close()
            except Exception:
                pass
        self.status = MdnsStatus(registered=False, advertised_ip=self.status.advertised_ip, port=self.port)

    def as_dict(self) -> dict[str, Any]:
        return {
            "registered": self.status.registered,
            "service_name": self.status.service_name,
            "advertised_ip": self.status.advertised_ip,
            "port": self.status.port,
            "error": self.status.error,
        }
