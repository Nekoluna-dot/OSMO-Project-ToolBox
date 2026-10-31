#!/usr/bin/env python3
"""OpenAI-compatible chat worker + helpers.

    ai-chat.py <prompt-file> <effort 0-3> <stream 0|1>   # ask (streams to /tmp/ai.out)
    ai-chat.py --models                                  # fetch the model list
    ai-chat.py --import                                  # api.json -> desktop-settings.cfg

Settings, in order of precedence:
    1. api.json          (kept where the file manager can see it, e.g. DCIM/api.json)
    2. $SC/desktop-settings.cfg   (written by the AI settings screen)

api.json accepts the usual spellings:
    { "base_url": "...", "api_key": "...", "model": "...",
      "effort": "medium", "stream": true }

Status of a request goes to /tmp/ai.status: running / done / error: <text>.
The model list goes to /tmp/ai.models, one id per line.
"""
import json
import os
import sys
import urllib.error
import urllib.request

SC = "/mnt/media_rw/emulated/StoryCam"
CFG = SC + "/desktop-settings.cfg"
OUT = "/tmp/ai.out"
STATUS = "/tmp/ai.status"
MODELS = "/tmp/ai.models"

# where api.json is looked for, in order (all reachable from the file manager)
JSON_PATHS = [
    "/mnt/media_rw/emulated/DCIM/api.json",
    "/mnt/media_rw/emulated/StoryCam/api.json",
    "/mnt/media_rw/emulated/api.json",
    "/mnt/api.json",
]

EFFORT_NAMES = ["low", "medium", "high"]      # index = effort - 1


def status(text, path=STATUS):
    try:
        with open(path, "w") as f:
            f.write(text + "\n")
    except OSError:
        pass


def find_json():
    for p in JSON_PATHS:
        if os.path.exists(p):
            return p
    return None


def load_json_cfg():
    p = find_json()
    if not p:
        return {}, None
    try:
        with open(p, "r", errors="replace") as f:
            raw = json.load(f)
    except Exception as e:                                   # noqa: BLE001
        status("warning: api.json 解析失败: %s" % e)
        return {}, p
    if not isinstance(raw, dict):
        return {}, p
    cfg = {}
    base = raw.get("base_url") or raw.get("baseURL") or raw.get("base") or raw.get("url")
    if base:
        cfg["ai_base"] = str(base)
    key = raw.get("api_key") or raw.get("apiKey") or raw.get("key") or raw.get("token")
    if key:
        cfg["ai_key"] = str(key)
    model = raw.get("model") or raw.get("default_model")
    if model:
        cfg["ai_model"] = str(model)
    eff = raw.get("effort") or raw.get("reasoning_effort") or raw.get("reasoningEffort")
    if eff is not None:
        if isinstance(eff, str):
            names = {"off": 0, "none": 0, "low": 1, "medium": 2, "mid": 2, "high": 3, "max": 3}
            cfg["ai_effort"] = str(names.get(eff.strip().lower(), 2))
        else:
            cfg["ai_effort"] = str(int(eff))
    if "stream" in raw:
        cfg["ai_stream"] = "1" if raw["stream"] else "0"
    return cfg, p


def load_cfg_file():
    cfg = {}
    try:
        with open(CFG, "r", errors="replace") as f:
            for line in f:
                line = line.rstrip("\n")
                if "=" in line:
                    k, v = line.split("=", 1)
                    cfg[k.strip()] = v.strip()
    except OSError:
        pass
    return cfg


def effective_cfg():
    cfg = load_cfg_file()
    jcfg, jpath = load_json_cfg()
    cfg.update(jcfg)                     # api.json wins
    return cfg, jpath


def norm_base(base):
    base = (base or "").strip().rstrip("/")
    if not base:
        return ""
    if "://" not in base:
        base = "http://" + base
    return base


def fetch_models():
    cfg, jpath = effective_cfg()
    base = norm_base(cfg.get("ai_base"))
    key = cfg.get("ai_key", "")
    if not base:
        status("error: 未配置 API 地址")
        return 3
    req = urllib.request.Request(base + "/models", method="GET")
    if key:
        req.add_header("Authorization", "Bearer " + key)
    try:
        with urllib.request.urlopen(req, timeout=60) as r:
            data = json.load(r)
    except urllib.error.HTTPError as e:
        status("error: HTTP %d (获取模型)" % e.code)
        return 4
    except Exception as e:                                   # noqa: BLE001
        status("error: %s" % e)
        return 5

    items = data.get("data") if isinstance(data, dict) else data
    ids = []
    if isinstance(items, list):
        for it in items:
            if isinstance(it, dict) and it.get("id"):
                ids.append(str(it["id"]))
            elif isinstance(it, str):
                ids.append(it)
    if not ids:
        status("error: 接口没有返回模型列表")
        return 6
    try:
        with open(MODELS, "w") as f:
            f.write("\n".join(ids) + "\n")
    except OSError as e:
        status("error: 写入模型列表失败 %s" % e)
        return 7
    status("models: %d" % len(ids))
    return 0


def do_import():
    """Merge api.json into the settings file the UI edits, so both agree."""
    jcfg, jpath = load_json_cfg()
    if not jpath:
        print("no api.json found")
        status("error: 没找到 api.json")
        return 3
    if not jcfg:
        print("api.json has no usable keys")
        status("error: api.json 里没有可用的配置")
        return 3

    lines = []
    try:
        with open(CFG, "r", errors="replace") as f:
            lines = f.read().splitlines()
    except OSError:
        pass
    keys = set(jcfg.keys())
    out = []
    for line in lines:
        k = line.split("=", 1)[0].strip() if "=" in line else None
        if k in keys:
            continue                     # replaced below
        out.append(line)
    for k, v in jcfg.items():
        out.append("%s=%s" % (k, v))
    tmp = CFG + ".tmp"
    with open(tmp, "w") as f:
        f.write("\n".join(x for x in out if x) + "\n")
    os.replace(tmp, CFG)
    print("imported from %s: %s" % (jpath, ", ".join(sorted(keys))))
    status("done")
    return 0


def ask(prompt_file, effort, stream):
    cfg, jpath = effective_cfg()
    base = norm_base(cfg.get("ai_base"))
    key = cfg.get("ai_key", "")
    model = cfg.get("ai_model", "")

    if not base or not model:
        status("error: 未配置 API 地址或模型")
        return 3

    try:
        with open(prompt_file, "r", errors="replace") as f:
            prompt = f.read()
    except OSError as e:
        status("error: 读取提示失败 %s" % e)
        return 3

    body = {
        "model": model,
        "messages": [{"role": "user", "content": prompt}],
        "stream": bool(stream),
    }
    if effort > 0:
        body["reasoning_effort"] = EFFORT_NAMES[min(effort, 3) - 1]

    req = urllib.request.Request(base + "/chat/completions",
                                 data=json.dumps(body).encode("utf-8"),
                                 method="POST")
    req.add_header("Content-Type", "application/json")
    if key:
        req.add_header("Authorization", "Bearer " + key)

    try:
        with open("/tmp/ai.request.json", "w") as f:
            json.dump({"url": base + "/chat/completions", "config_from": jpath,
                       "body": body}, f, ensure_ascii=False)
    except OSError:
        pass

    try:
        out = open(OUT, "w", encoding="utf-8")
    except OSError as e:
        status("error: 无法写入输出 %s" % e)
        return 3

    try:
        with urllib.request.urlopen(req, timeout=180) as r:
            if stream:
                for raw in r:
                    line = raw.decode("utf-8", "replace").strip()
                    if not line.startswith("data:"):
                        continue
                    data = line[5:].strip()
                    if data == "[DONE]":
                        break
                    try:
                        j = json.loads(data)
                    except ValueError:
                        continue
                    for ch in j.get("choices") or []:
                        delta = ch.get("delta") or {}
                        txt = delta.get("content") or ""
                        if txt:
                            out.write(txt)
                            out.flush()
            else:
                j = json.load(r)
                msg = (j.get("choices") or [{}])[0].get("message") or {}
                out.write(msg.get("content") or "")
        out.close()
        status("done")
        return 0
    except urllib.error.HTTPError as e:
        out.close()
        detail = ""
        try:
            detail = e.read().decode("utf-8", "replace")[:300]
        except Exception:
            pass
        status("error: HTTP %d %s" % (e.code, detail))
        return 4
    except Exception as e:                                   # noqa: BLE001
        out.close()
        status("error: %s" % e)
        return 5


def do_export():
    """Write the settings the UI edits back into api.json.

    api.json wins over the settings file, so without this a change made on the
    device (new model, other effort) would be shadowed by a stale api.json and
    the screen would show something the request does not use.
    """
    cfg = load_cfg_file()
    p = find_json() or JSON_PATHS[0]
    try:
        eff = int(cfg.get("ai_effort", "2"))
    except ValueError:
        eff = 2
    names = {0: "off", 1: "low", 2: "medium", 3: "high"}
    doc = {
        "base_url": cfg.get("ai_base", ""),
        "api_key": cfg.get("ai_key", ""),
        "model": cfg.get("ai_model", ""),
        "effort": names.get(eff, "medium"),
        "stream": cfg.get("ai_stream", "1") == "1",
    }
    try:
        with open(p, "w") as f:
            json.dump(doc, f, ensure_ascii=False, indent=2)
            f.write("\n")
    except OSError as e:
        status("error: 写入 api.json 失败 %s" % e)
        return 3
    print("exported to %s" % p)
    return 0


def main():
    a = sys.argv[1:]
    if a and a[0] == "--models":
        return fetch_models()
    if a and a[0] == "--import":
        return do_import()
    if a and a[0] == "--export":
        return do_export()
    if len(a) < 3:
        status("error: bad arguments")
        return 2
    return ask(a[0], int(a[1]), int(a[2]))


if __name__ == "__main__":
    sys.exit(main())
