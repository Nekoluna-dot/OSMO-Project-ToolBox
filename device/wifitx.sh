#!/bin/sh
# wifitx.sh start|stop|status — HTTP 文件服务，浏览器下载 DCIM 文件
PIDF=/tmp/wifitx.pid
LOGF=/tmp/wifitx.log
PORT=8899
ROOT=/mnt/media_rw/emulated/DCIM

wifi_ip() {
  ip -o -4 addr show wlan0 2>/dev/null | awk '{print $4}' | cut -d/ -f1
}

case "$1" in
  start)
    if [ -f "$PIDF" ] && kill -0 "$(cat $PIDF 2>/dev/null)" 2>/dev/null; then
      echo "already|http://$(wifi_ip):$PORT"
      exit 0
    fi
    IP=$(wifi_ip)
    if [ -z "$IP" ]; then
      echo "error|没有 WiFi IP（先连网或开热点）"
      exit 1
    fi
    cat > /tmp/wifitx_index.py <<'PYEOF'
import http.server, socketserver, os, urllib.parse, html

ROOT = "/mnt/media_rw/emulated/DCIM"
PORT = 8899

def human(sz):
    if sz >= 1024**3:
        return "%.1f GB" % (sz / 1024.0**3)
    if sz >= 1024**2:
        return "%.1f MB" % (sz / 1024.0**2)
    return "%.0f KB" % (sz / 1024.0)

PAGE = """<!DOCTYPE html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Action 5 Pro</title>
<style>
body{{background:#0b0e14;color:#e6ebf5;font-family:system-ui,-apple-system,sans-serif;margin:0;padding:16px}}
h1{{font-size:20px;font-weight:600;margin:0 0 4px}}
.sub{{color:#7c869c;font-size:13px;margin-bottom:16px}}
table{{width:100%;border-collapse:collapse;font-size:14px}}
td{{padding:10px 6px;border-bottom:1px solid #1c2230}}
a{{color:#60a5fa;text-decoration:none}}
a:hover{{text-decoration:underline}}
.s{{color:#7c869c;white-space:nowrap;text-align:right;padding-right:12px}}
.d{{display:inline-block;padding:4px 12px;background:#1a2130;border-radius:6px;font-size:13px}}
.empty{{color:#7c869c;padding:24px 0}}
</style></head><body>
<h1>Action 5 Pro</h1>
<div class="sub">DCIM · {count} 个文件 · 点击下载</div>
<table>{rows}</table>
</body></html>"""

class H(http.server.SimpleHTTPRequestHandler):
    def __init__(self, *a, **kw):
        super().__init__(*a, directory=ROOT, **kw)

    def do_GET(self):
        if self.path in ("/", "/index.html"):
            self.send_index()
        else:
            super().do_GET()

    def send_index(self):
        items = []
        try:
            for name in sorted(os.listdir(ROOT), reverse=True):
                p = os.path.join(ROOT, name)
                if os.path.isfile(p):
                    items.append((name, os.path.getsize(p)))
            rows = []
            for name, sz in items:
                q = urllib.parse.quote(name)
                rows.append(
                    '<tr><td><a href="/{q}">{n}</a></td>'
                    '<td class="s">{s}</td>'
                    '<td><a class="d" href="/{q}" download>下载</a></td></tr>'
                    .format(q=q, n=html.escape(name), s=human(sz)))
            body = PAGE.format(count=len(items),
                               rows="".join(rows) or '<tr><td class="empty">还没有文件</td></tr>')
            b = body.encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(b)))
            self.end_headers()
            self.wfile.write(b)
        except Exception as e:
            self.send_error(500, str(e))

    def log_message(self, fmt, *args):
        pass

socketserver.TCPServer.allow_reuse_address = True
with socketserver.ThreadingTCPServer(("0.0.0.0", PORT), H) as httpd:
    httpd.serve_forever()
PYEOF
    nohup python3 /tmp/wifitx_index.py > $LOGF 2>&1 &
    echo $! > $PIDF
    sleep 2
    if kill -0 "$(cat $PIDF)" 2>/dev/null; then
      echo "ok|http://$IP:$PORT"
    else
      echo "error|启动失败: $(tail -2 $LOGF 2>/dev/null | tr '\n' ' ')"
    fi
    ;;

  stop)
    [ -f "$PIDF" ] && kill -9 "$(cat $PIDF 2>/dev/null)" 2>/dev/null
    rm -f $PIDF
    pkill -9 -f wifitx_index.py 2>/dev/null
    echo "stopped"
    ;;

  status)
    if [ -f "$PIDF" ] && kill -0 "$(cat $PIDF 2>/dev/null)" 2>/dev/null; then
      echo "running|http://$(wifi_ip):$PORT"
    else
      echo "stopped"
    fi
    ;;

  *) echo "用法: $0 start|stop|status" ;;
esac