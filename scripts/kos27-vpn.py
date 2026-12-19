#!/usr/bin/env python3
"""
KOS27 v14.0 Native VPN Link Parser & Controller (sing-box v1.10.7 backend)
Supports: vless:// (Reality/TLS/WS/gRPC), vmess://, trojan://, ss://, hysteria2://, hy2://, and https:// subscriptions!
Usage:
  kos27-vpn.py connect "<link>"
  kos27-vpn.py disconnect
  kos27-vpn.py status
"""
import sys, os, json, base64, urllib.parse, urllib.request, subprocess, time, signal

PID_FILE = "/tmp/kos27_vpn.pid"
CFG_FILE = "/tmp/kos27_vpn.json"
LOG_FILE = "/tmp/kos27_vpn.log"
INFO_FILE = "/tmp/kos27_vpn.info"
SING_BIN = "/usr/local/bin/sing-box"

def b64_decode_str(s: str) -> str:
    s = s.strip().replace("-", "+").replace("_", "/")
    pad = (-len(s)) % 4
    s += "=" * pad
    return base64.b64decode(s).decode("utf-8", errors="ignore")

def resolve_subscription(link: str) -> str:
    if not (link.startswith("http://") or link.startswith("https://")):
        return link
    req = urllib.request.Request(link, headers={"User-Agent": "KOS27-VPN/20.5"})
    with urllib.request.urlopen(req, timeout=10) as resp:
        raw = resp.read(524288).decode("utf-8", errors="ignore").strip()
    schemes = ("vless://", "vmess://", "trojan://", "ss://", "hysteria2://", "hy2://")
    text = raw
    if not any(s in raw for s in schemes):
        try:
            text = b64_decode_str(raw)
        except Exception:
            pass
    for line in text.splitlines():
        ls = line.strip()
        if any(ls.startswith(s) for s in schemes):
            return ls
    raise ValueError("Подписка не содержит поддерживаемых VPN-ссылок")

def parse_transport_and_tls(q: dict, host: str, default_tls: bool = False):
    tls = None
    sec = q.get("security", ["tls" if default_tls else "none"])[0].lower()
    sni = q.get("sni", [q.get("host", [host])[0]])[0] or host
    if sec in ("tls", "reality"):
        tls = {
            "enabled": True,
            "server_name": sni,
            "insecure": q.get("allowInsecure", ["0"])[0] in ("1", "true"),
        }
        fp = q.get("fp", ["chrome"])[0] or "chrome"
        tls["utls"] = {"enabled": True, "fingerprint": fp}
        if sec == "reality":
            tls["reality"] = {
                "enabled": True,
                "public_key": q.get("pbk", [""])[0],
                "short_id": q.get("sid", [""])[0],
            }
    transport = None
    net = q.get("type", ["tcp"])[0].lower()
    if net == "ws":
        transport = {"type": "ws", "path": q.get("path", ["/"])[0] or "/"}
        wh = q.get("host", [""])[0]
        if wh:
            transport["headers"] = {"Host": wh}
    elif net == "grpc":
        transport = {"type": "grpc", "service_name": q.get("serviceName", [""])[0]}
    elif net in ("http", "h2"):
        transport = {"type": "http", "path": q.get("path", ["/"])[0] or "/"}
    return tls, transport

def parse_link(raw_link: str):
    link = resolve_subscription(raw_link.strip())
    if link.startswith("vless://"):
        u = urllib.parse.urlparse(link)
        q = urllib.parse.parse_qs(u.query)
        host = u.hostname or ""
        port = u.port or 443
        uuid = urllib.parse.unquote(u.username or "")
        out = {"type": "vless", "tag": "proxy", "server": host, "server_port": port, "uuid": uuid}
        flow = q.get("flow", [""])[0]
        if flow:
            out["flow"] = flow
        tls, tr = parse_transport_and_tls(q, host, False)
        if tls: out["tls"] = tls
        if tr: out["transport"] = tr
        if not host or not (1 <= int(port) <= 65535): raise ValueError("Неверный адрес или порт VLESS")
        return out, "VLESS", host, port

    if link.startswith("trojan://"):
        u = urllib.parse.urlparse(link)
        q = urllib.parse.parse_qs(u.query)
        host = u.hostname or ""
        port = u.port or 443
        pwd = urllib.parse.unquote(u.username or "")
        out = {"type": "trojan", "tag": "proxy", "server": host, "server_port": port, "password": pwd}
        tls, tr = parse_transport_and_tls(q, host, True)
        if tls: out["tls"] = tls
        if tr: out["transport"] = tr
        if not host or not (1 <= int(port) <= 65535): raise ValueError("Неверный адрес или порт Trojan")
        return out, "Trojan", host, port

    if link.startswith("vmess://"):
        data = json.loads(b64_decode_str(link[8:]))
        host = str(data.get("add", ""))
        port = int(data.get("port", 443))
        out = {
            "type": "vmess", "tag": "proxy",
            "server": host, "server_port": port,
            "uuid": str(data.get("id", "")),
            "alter_id": int(data.get("aid", 0)),
            "security": str(data.get("scy", "auto") or "auto"),
        }
        if str(data.get("tls", "")).lower() == "tls":
            out["tls"] = {"enabled": True, "server_name": data.get("sni") or data.get("host") or host, "insecure": True}
        net = str(data.get("net", "tcp")).lower()
        if net == "ws":
            out["transport"] = {"type": "ws", "path": data.get("path") or "/"}
            if data.get("host"):
                out["transport"]["headers"] = {"Host": data["host"]}
        elif net == "grpc":
            out["transport"] = {"type": "grpc", "service_name": data.get("path") or ""}
        if not host or not (1 <= int(port) <= 65535): raise ValueError("Неверный адрес или порт VMess")
        return out, "VMess", host, port

    if link.startswith("ss://"):
        body = link[5:].split("#", 1)[0].split("?", 1)[0]
        if "@" in body:
            cred, hp = body.split("@", 1)
            cred = urllib.parse.unquote(cred)
            if ":" not in cred:
                cred = b64_decode_str(cred)
        else:
            dec = b64_decode_str(body)
            if "@" not in dec:
                raise ValueError("Неверный формат Shadowsocks (отсутствует @host:port)")
            cred, hp = dec.rsplit("@", 1)
        if ":" not in cred: raise ValueError("Неверный формат Shadowsocks (ожидается method:password)")
        method, pwd = cred.split(":", 1)
        if ":" not in hp: raise ValueError("Неверный адрес или порт Shadowsocks")
        if hp.startswith("["):
            host, port_s = hp.rsplit(":", 1)
            host = host.strip("[]")
        else:
            host, port_s = hp.rsplit(":", 1)
        port = int(port_s)
        out = {"type": "shadowsocks", "tag": "proxy", "server": host, "server_port": port, "method": method, "password": pwd}
        if not host or not (1 <= int(port) <= 65535): raise ValueError("Неверный адрес или порт Shadowsocks")
        return out, "Shadowsocks", host, port

    if link.startswith("hysteria2://") or link.startswith("hy2://"):
        norm = "https://" + link.split("://", 1)[1]
        u = urllib.parse.urlparse(norm)
        q = urllib.parse.parse_qs(u.query)
        host = u.hostname or ""
        port = u.port or 443
        pwd = urllib.parse.unquote(u.username or "")
        sni = q.get("sni", [host])[0] or host
        out = {
            "type": "hysteria2", "tag": "proxy",
            "server": host, "server_port": port, "password": pwd,
            "tls": {"enabled": True, "server_name": sni, "insecure": q.get("insecure", ["0"])[0] in ("1", "true")},
        }
        obfs = q.get("obfs", [""])[0]
        if obfs and obfs != "none":
            out["obfs"] = {"type": obfs, "password": q.get("obfs-password", [""])[0]}
        if not host or not (1 <= int(port) <= 65535):
            raise ValueError("Неверный адрес или порт Hysteria2")
        return out, "Hysteria2", host, port

    raise ValueError("Неизвестный формат ссылки (нужно vless://, vmess://, trojan://, ss://, hy2:// или https://)")

def build_singbox_config(outbound: dict) -> dict:
    return {
        "log": {"level": "warn", "output": LOG_FILE},
        "dns": {
            "servers": [
                {"tag": "remote", "address": "https://1.1.1.1/dns-query", "detour": "proxy"},
                {"tag": "local",  "address": "1.1.1.1", "detour": "direct"},
            ],
            "rules": [{"outbound": "any", "server": "local"}],
            "strategy": "ipv4_only",
        },
        "inbounds": [
            {
                "type": "tun",
                "tag": "tun-in",
                "interface_name": "kosvpn0",
                "inet4_address": "172.19.0.1/30",
                "auto_route": True,
                "strict_route": True,
                "stack": "system",
                "sniff": True,
            },
            {
                "type": "mixed",
                "tag": "mixed-in",
                "listen": "127.0.0.1",
                "listen_port": 10808,
                "sniff": True,
            },
        ],
        "outbounds": [
            outbound,
            {"type": "direct", "tag": "direct"},
            {"type": "dns",    "tag": "dns-out"},
        ],
        "route": {
            "rules": [
                {"protocol": "dns", "outbound": "dns-out"},
                {"ip_is_private": True, "outbound": "direct"},
            ],
            "auto_detect_interface": True,
            "final": "proxy",
        },
    }

def stop_vpn():
    if os.path.exists(PID_FILE):
        try:
            with open(PID_FILE, encoding="utf-8") as _pf: pid = int(_pf.read().strip())
            comm_p = f"/proc/{pid}/comm"
            if os.path.isfile(comm_p):
                with open(comm_p, encoding="utf-8", errors="ignore") as _cf:
                    if "sing-box" in _cf.read():
                        os.kill(pid, signal.SIGTERM)
                        time.sleep(0.3)
        except Exception:
            pass
        try: os.remove(PID_FILE)
        except Exception: pass
    subprocess.run(["pkill", "-x", "sing-box"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try: os.remove(INFO_FILE)
    except Exception: pass

def is_running() -> bool:
    if not os.path.exists(PID_FILE):
        return False
    try:
        with open(PID_FILE, encoding="utf-8") as _pf: pid = int(_pf.read().strip())
        os.kill(pid, 0)
        return True
    except Exception:
        return False

def main():
    if len(sys.argv) < 2:
        print("ERR|Нет команды")
        sys.exit(1)
    cmd = sys.argv[1]
    if cmd == "disconnect":
        stop_vpn()
        print("OK|VPN отключён")
        return
    if cmd == "status":
        if is_running() and os.path.exists(INFO_FILE):
            with open(INFO_FILE, encoding="utf-8") as _if: print("ON|" + _if.read().strip())
        else:
            print("OFF|Отключено")
        return
    if cmd == "parse-test" and len(sys.argv) >= 3:
        try:
            out, proto, host, port = parse_link(sys.argv[2])
            cfg = build_singbox_config(out)
            print(f"OK|{proto}|{host}:{port}|inbounds={len(cfg['inbounds'])}")
        except Exception as e:
            print(f"ERR|{e}")
            sys.exit(1)
        return
    if cmd == "connect" and len(sys.argv) >= 3:
        raw = sys.argv[2].strip()
        if not raw:
            print("ERR|Вставьте ссылку VPN")
            sys.exit(1)
        stop_vpn()
        try:
            out, proto, host, port = parse_link(raw)
        except Exception as e:
            print(f"ERR|{e}")
            sys.exit(1)
        cfg = build_singbox_config(out)
        cfd = os.open(CFG_FILE, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
        with os.fdopen(cfd, "w", encoding="utf-8") as f:
            json.dump(cfg, f, indent=2)
        if not os.path.exists(SING_BIN):
            print("ERR|Ядро VPN (sing-box) не найдено")
            sys.exit(1)
        proc = subprocess.Popen(
            [SING_BIN, "run", "-c", CFG_FILE],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            start_new_session=True,
        )
        with open(PID_FILE, "w") as f:
            f.write(str(proc.pid))
        time.sleep(1.2)
        if proc.poll() is not None:
            try: os.remove(PID_FILE)
            except Exception: pass
            err_hint = "Ошибка запуска sing-box"
            if os.path.exists(LOG_FILE):
                with open(LOG_FILE, encoding="utf-8", errors="ignore") as _lf: lines = [l.strip() for l in _lf.read().splitlines() if l.strip()]
                if lines:
                    err_hint = lines[-1][:70]
            print(f"ERR|{err_hint}")
            sys.exit(1)
        info = f"{proto} ({host}:{port})"
        with open(INFO_FILE, "w", encoding="utf-8") as f:
            f.write(info)
        print(f"OK|{info}")
        return
    print("ERR|Неизвестная команда")
    sys.exit(1)

if __name__ == "__main__":
    main()
