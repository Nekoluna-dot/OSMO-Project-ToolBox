#!/usr/bin/env python3
"""ewtool — 离线解析 DJI EWUI 二进制的类表 / 对象模型 / 方法槽。

用法:
    python ewtool.py classes  <dji_gui> [-o out.csv]
    python ewtool.py tree     <dji_gui> [--root "Core::View"] [--depth 6]
    python ewtool.py class    <dji_gui> --name "Widgets::ListItem"
    python ewtool.py slots    <dji_gui> --name "Core::Root"

依据（全部实测于 AC204 / dji_gui_on_disp0, sha256 b790d976…）:
  vtable +0x00  u32  magic 0x434C4153 ('SALC')
  vtable +0x08  char* 类名（"Core::Group"）
  vtable +0x10  vtable* 父类（EwCastObject 沿此链上溯）
  vtable +0x18  数据表（成员/类信息，本工具不解释）
  vtable +0x20  u32 实例字节数
  vtable +0x24  u32 基类字节数
  vtable +0x40  方法槽 0 = __Init，每 8 字节一槽
"""
import argparse
import csv
import struct
import sys

MAGIC = 0x434C4153
SLOT_INIT = 0x40

# 方法槽顺序（Core::Group 33 槽；Core::Root 追加 3 个输入分派槽）
SLOT_NAMES = [
    "__Init", "__ReInit", "__Done", "initLayoutContext", "GetRoot", "Draw",
    "HandleEvent", "CursorHitTest", "ArrangeView", "MoveView", "GetExtent",
    "ChangeViewState", "OnSetBounds", "recalculateLayout", "OnSetFocus",
    "OnSetBuffered", "OnSetEnabled", "OnSetOpacity", "OnSetVisible",
    "DispatchEvent", "BroadcastEvent", "UpdateLayout", "UpdateViewState",
    "InvalidateArea", "FindViewAtPosition", "FindNextView", "FindSiblingView",
    "RestackBack", "RestackTop", "Restack", "Remove", "AddBehind", "Add",
    "DriveKeyboardHitting", "DriveMultiTouchMovement", "DriveMultiTouchHitting",
]


class Elf:
    def __init__(self, path):
        self.d = open(path, "rb").read()
        (self.type, self.machine, _, self.entry, self.phoff, self.shoff, _,
         _, self.phentsize, self.phnum, self.shentsize, self.shnum,
         self.shstrndx) = struct.unpack_from("<HHIQQQIHHHHHH", self.d, 16)
        self.ph = [struct.unpack_from("<IIQQQQQQ", self.d,
                                      self.phoff + i * self.phentsize)
                   for i in range(self.phnum)]
        sh = [struct.unpack_from("<IIQQQQIIQQ", self.d,
                                 self.shoff + i * self.shentsize)
              for i in range(self.shnum)]
        shstr = self.d[sh[self.shstrndx][4]:sh[self.shstrndx][4] + sh[self.shstrndx][5]]
        self.sections = []
        for s in sh:
            end = shstr.find(b"\0", s[0])
            self.sections.append((shstr[s[0]:end].decode(errors="replace"), s))

    def off(self, vaddr):
        """vaddr → file offset. LOAD 段之间可能有对齐间隙，优先用段表。"""
        for typ, _, off, va, _, filesz, _, _ in self.ph:
            if typ == 1 and va <= vaddr < va + filesz:
                return off + (vaddr - va)
        for _, s in self.sections:
            if s[1] != 8 and s[3] <= vaddr < s[3] + s[5]:
                return s[4] + (vaddr - s[3])
        return None

    def qword(self, vaddr, delta=0):
        off = self.off(vaddr + delta)
        return struct.unpack_from("<Q", self.d, off)[0] if off is not None else None

    def dword(self, vaddr, delta=0):
        off = self.off(vaddr + delta)
        return struct.unpack_from("<I", self.d, off)[0] if off is not None else None

    def cstr(self, vaddr):
        off = self.off(vaddr)
        if off is None:
            return None
        end = self.d.find(b"\0", off)
        raw = self.d[off:end]
        if len(raw) > 160 or any(c < 32 or c >= 127 for c in raw):
            return None
        return raw.decode()

    def section(self, name):
        for n, s in self.sections:
            if n == name:
                return s
        return None

    def symbols(self):
        """返回 (name→(value,size,type), value→name)。"""
        dt, st = self.section(".dynsym"), self.section(".dynstr")
        if not dt or not st:
            return {}, {}
        strt = self.d[st[4]:st[4] + st[5]]
        byname, byaddr = {}, {}
        for i in range(dt[5] // 24):
            n, info, _, _, val, size = struct.unpack_from("<IBBHQQ", self.d,
                                                          dt[4] + i * 24)
            if not n:
                continue
            end = strt.find(b"\0", n)
            name = strt[n:end].decode(errors="replace")
            byname.setdefault(name, (val, size, info & 0xF))
            if val:
                byaddr.setdefault(val, name)
        return byname, byaddr

    def vtables(self):
        """扫描 .data.rel.ro 中的 'SALC' 魔数，得到全部类 vtable。"""
        dr = self.section(".data.rel.ro") or self.section(".data")
        lo, hi = dr[4], dr[4] + dr[5]
        found, i = [], lo
        pattern = struct.pack("<I", MAGIC)
        while True:
            i = self.d.find(pattern, i, hi)
            if i < 0:
                break
            found.append(dr[3] + (i - dr[4]))
            i += 4
        return found

    def classes(self):
        out = {}
        for v in self.vtables():
            name = self.cstr(self.qword(v, 8))
            size = self.dword(v, 0x20)
            base = self.dword(v, 0x24)
            parent = self.qword(v, 0x10)
            out[v] = {"name": name, "size": size, "base": base, "parent": parent}
        return out


def cmd_classes(elf, args):
    classes = elf.classes()
    rows = [(c["name"], hex(v), c["size"], c["base"],
             classes[c["parent"]]["name"] if c["parent"] in classes else "")
            for v, c in classes.items()]
    with open(args.output, "w", newline="", encoding="utf-8") as fh:
        w = csv.writer(fh)
        w.writerow(["class", "vtable", "size", "base_size", "parent"])
        w.writerows(rows)
    print("classes=%d -> %s" % (len(rows), args.output))


def cmd_tree(elf, args):
    classes = elf.classes()
    children = {}
    for v, c in classes.items():
        if c["parent"] in classes:
            children.setdefault(c["parent"], []).append(v)
    roots = [v for v, c in classes.items()
             if c["parent"] not in classes and c["name"] == args.root]
    if not roots:
        roots = [v for v, c in classes.items() if c["parent"] not in classes]
    def walk(v, depth):
        c = classes[v]
        print("  " * depth + (c["name"] or "?"))
        if depth >= args.depth:
            return
        for ch in sorted(children.get(v, []), key=lambda x: classes[x]["name"] or ""):
            walk(ch, depth + 1)
    for r in roots:
        walk(r, 0)


def cmd_class(elf, args):
    classes = elf.classes()
    hit = [(v, c) for v, c in classes.items() if c["name"] == args.name]
    if not hit:
        print("not found")
        return
    v, c = hit[0]
    parent = classes.get(c["parent"], {}).get("name")
    print("%s\n  vtable=0x%x size=0x%x base=0x%x parent=%s"
          % (c["name"], v, c["size"], c["base"], parent))
    byname, byaddr = elf.symbols()
    off = SLOT_INIT
    while True:
        fn = elf.qword(v, off)
        if fn is None or not (0x4000 < fn < 0x3900000):
            break
        print("  +0x%03x  %-28s 0x%x  %s"
              % (off, SLOT_NAMES[(off - SLOT_INIT) // 8]
                 if off - SLOT_INIT < 8 * len(SLOT_NAMES) else "slot%d" % off,
                 fn, byaddr.get(fn, "?")))
        off += 8


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    p1 = sub.add_parser("classes")
    p1.add_argument("binary")
    p1.add_argument("-o", "--output", default="ew_classes.csv")
    p2 = sub.add_parser("tree")
    p2.add_argument("binary")
    p2.add_argument("--root", default="Core::View")
    p2.add_argument("--depth", type=int, default=6)
    p3 = sub.add_parser("class")
    p3.add_argument("binary")
    p3.add_argument("--name", required=True)
    p4 = sub.add_parser("slots")
    p4.add_argument("binary")
    p4.add_argument("--name", required=True)
    args = ap.parse_args()
    elf = Elf(args.binary)
    {"classes": cmd_classes, "tree": cmd_tree,
     "class": cmd_class, "slots": cmd_class}[args.cmd](elf, args)


if __name__ == "__main__":
    main()
