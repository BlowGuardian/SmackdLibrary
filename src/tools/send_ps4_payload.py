# C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/tools/send_ps4_payload.py
# Python3 / send_ps4_payload.py / Windows-Linux host / PS4 GoldHEN Payload & Apex Dump Scanner

import argparse
import ftplib
import io
import re
import socket
import struct
import sys
from pathlib import Path


def send_binloader_payload(host: str, port: int, payload_path: Path, timeout: float = 8.0) -> None:
    data = payload_path.read_bytes()
    with socket.create_connection((host, port), timeout=timeout) as sock:
        sock.sendall(data)
    print(f"Sent {len(data)} bytes from {payload_path} to {host}:{port}")


def ftp_pull_file(host: str, port: int, remote_path: str, local_out: Path, timeout: float = 15.0) -> None:
    ftp = ftplib.FTP()
    ftp.connect(host, port, timeout=timeout)
    ftp.login()
    try:
        local_out.parent.mkdir(parents=True, exist_ok=True)
        with local_out.open("wb") as fp:
            ftp.retrbinary(f"RETR {remote_path}", fp.write)
    finally:
        ftp.quit()
    print(f"Downloaded {remote_path} -> {local_out} ({local_out.stat().st_size} bytes)")


def ftp_push_prx(host: str, port: int, local_prx: Path, remote_path: str, timeout: float = 15.0) -> None:
    ftp = ftplib.FTP()
    ftp.connect(host, port, timeout=timeout)
    ftp.login()
    try:
        with local_prx.open("rb") as fp:
            ftp.storbinary(f"STOR {remote_path}", fp)
    finally:
        ftp.quit()
    print(f"Uploaded {local_prx} -> ftp://{host}:{port}{remote_path}")


def scan_apex_eboot(eboot_path: Path) -> None:
    data = eboot_path.read_bytes()
    if data[:4] != b"\x7fELF":
        raise SystemExit(f"Error: {eboot_path} is not a decrypted ELF (magic={data[:4]!r}). Dump decrypted eboot.bin first.")

    e_phoff = struct.unpack_from("<Q", data, 32)[0]
    e_phentsize = struct.unpack_from("<H", data, 54)[0]
    e_phnum = struct.unpack_from("<H", data, 56)[0]
    segs = []
    for i in range(e_phnum):
        p_type, p_flags, p_off, p_vaddr, _, p_filesz, _, _ = struct.unpack_from("<IIQQQQQQ", data, e_phoff + i * e_phentsize)
        if p_type == 1:
            segs.append((p_off, p_vaddr, p_filesz))

    def off_to_rva(file_off: int) -> int | None:
        base_va = min(s[1] for s in segs) if segs else 0
        for p_off, p_vaddr, p_filesz in segs:
            if p_off <= file_off < p_off + p_filesz:
                return (p_vaddr - base_va) + (file_off - p_off)
        return None

    r5_ver = sorted(set(re.findall(rb"R5ps4_[A-Za-z0-9_.\-]{8,72}", data)))
    print(f"ELF size: {len(data)} bytes | Segments: {len(segs)}")
    print("Build strings:", [s.decode("ascii", "ignore") for s in r5_ver[:6]])

    for sym in [
        b"prop_survival",
        b"mp_ability_sniper_ult",
        b"mp_weapon_mobile_hmg",
        b"cam_idealdist",
        b"r_lod_switch_scale",
        b"cl_showfps",
        b"survival_item_heirloom_no_los_check",
    ]:
        pos = data.find(sym)
        rva = off_to_rva(pos) if pos >= 0 else None
        print(f"  {sym.decode():38s} -> {'0x%X' % rva if rva is not None else 'NOT FOUND'}")


def main() -> int:
    ap = argparse.ArgumentParser(description="PS4 Payload / FTP / Apex eboot scanner helper")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_send = sub.add_parser("send-payload", help="Send a .bin payload to GoldHEN BinLoader (port 9090)")
    p_send.add_argument("--host", required=True)
    p_send.add_argument("--port", type=int, default=9090)
    p_send.add_argument("payload", type=Path)

    p_pull = sub.add_parser("pull", help="Pull dumped eboot.bin or logs over FTP (port 2121)")
    p_pull.add_argument("--host", required=True)
    p_pull.add_argument("--port", type=int, default=2121)
    p_pull.add_argument("remote")
    p_pull.add_argument("local", type=Path)

    p_push = sub.add_parser("push-prx", help="Upload getsmackd_apex.prx to PS4 over FTP")
    p_push.add_argument("--host", required=True)
    p_push.add_argument("--port", type=int, default=2121)
    p_push.add_argument("local", type=Path)
    p_push.add_argument("remote")

    p_scan = sub.add_parser("scan-eboot", help="Scan decrypted Apex eboot.bin ELF for build strings & ConVars")
    p_scan.add_argument("eboot", type=Path)

    args = ap.parse_args()
    if args.cmd == "send-payload":
        send_binloader_payload(args.host, args.port, args.payload)
    elif args.cmd == "pull":
        ftp_pull_file(args.host, args.port, args.remote, args.local)
    elif args.cmd == "push-prx":
        ftp_push_prx(args.host, args.port, args.local, args.remote)
    elif args.cmd == "scan-eboot":
        scan_apex_eboot(args.eboot)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
