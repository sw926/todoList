#!/usr/bin/env python3
"""查看 Windows exe 里嵌入的资源：清单、图标尺寸、对话框模板。

在非 Windows 的开发机上交叉编译后，用它核对产物（不需要 Windows 工具）：

    python3 tools/pe_resources.py SimpleTodo.exe

重点看两份 RT_MANIFEST：#1 不应依赖公共控件（否则系统解析不了并行程序集时
程序无法启动），#2 带公共控件依赖、且 processorArchitecture 与目标位数一致。
"""
import re
import struct
import sys

TYPES = {3: "RT_ICON", 14: "RT_GROUP_ICON", 5: "RT_DIALOG", 24: "RT_MANIFEST"}


def dump(path):
    d = open(path, "rb").read()
    u16 = lambda o: struct.unpack_from("<H", d, o)[0]
    u32 = lambda o: struct.unpack_from("<I", d, o)[0]

    pe = u32(0x3C)
    if d[pe:pe + 4] != b"PE\0\0":
        raise SystemExit("not a PE file: " + path)
    nsec, optsz, magic = u16(pe + 6), u16(pe + 20), u16(pe + 24)
    rbase = u32(pe + 24 + (112 if magic == 0x20B else 96) + 16)   # 资源目录的 RVA
    base = None
    for i in range(nsec):
        _, vsize, va, rawsize, raw = struct.unpack_from("<8sIIII", d, pe + 24 + optsz + 40 * i)
        if va <= rbase < va + max(vsize, rawsize):
            base = raw - (rbase - va)                                # 资源节在文件里的偏移
    if base is None:
        raise SystemExit("no resource section")

    def read_name(off):
        if u16(off) == 0xFFFF:
            return "#%d" % u16(off + 2)
        s = ""
        while u16(off):
            s += chr(u16(off))
            off += 2
        return s

    def walk(off, prefix, out):
        # off 相对资源节开头；目录项里的偏移也都是相对资源节，只有数据项里是 RVA
        for i in range(u16(base + off + 12) + u16(base + off + 14)):
            nm, val = struct.unpack_from("<II", d, base + off + 16 + 8 * i)
            key = read_name(base + (nm & 0x7FFFFFFF)) if nm & 0x80000000 else "#%d" % nm
            if val & 0x80000000:
                walk(val & 0x7FFFFFFF, prefix + [key], out)
            else:
                rva, size = struct.unpack_from("<II", d, base + val)
                out.append((prefix + [key], d[base + rva - rbase:base + rva - rbase + size]))

    resources = []
    walk(0, [], resources)
    for res_path, data in resources:
        kind = TYPES.get(int(res_path[0][1:]), "?")
        print("resource %-18s %-14s %6d bytes" % ("/".join(res_path), kind, len(data)))
        if kind == "RT_MANIFEST":
            # 注释里也会提到 Common-Controls，判断依赖前先剥掉注释
            text = re.sub(r"<!--.*?-->", "", data.decode("utf-8", "replace"), flags=re.S)
            for ident in re.findall(r"<assemblyIdentity[^>]*>", text):
                print("           ", ident)
            print("            depends on Common-Controls:", "Microsoft.Windows.Common-Controls" in text)
        elif kind == "RT_GROUP_ICON":
            n = struct.unpack_from("<H", data, 4)[0]
            print("            sizes:", [data[6 + 14 * i] for i in range(n)])
        elif kind == "RT_DIALOG":
            dump_dialog(data)


def dump_dialog(data):
    """DLGTEMPLATEEX（资源脚本里的 DIALOGEX 语句）：
    头 → 菜单 / 类 / 标题 → 字体 → 各控件项（每项按 DWORD 对齐）"""
    _, _, _, exstyle, style, count = struct.unpack_from("<HHIIIH", data, 0)
    x, y, cx, cy = struct.unpack_from("<hhhh", data, 18)
    print("            DIALOGEX style=%08x ex=%x items=%d size=(%dx%d)" % (style, exstyle, count, cx, cy))
    pos = [26]

    def read_sz_or_ord():
        if struct.unpack_from("<H", data, pos[0])[0] == 0xFFFF:      # 系统类的原子
            atom = struct.unpack_from("<H", data, pos[0] + 2)[0]
            pos[0] += 4
            return "#%d" % atom
        s = ""
        while True:
            c = struct.unpack_from("<H", data, pos[0])[0]
            pos[0] += 2
            if c == 0:
                return s
            s += chr(c)

    read_sz_or_ord()                                                # 菜单
    read_sz_or_ord()                                                # 窗口类
    title = read_sz_or_ord()                                        # 标题
    if style & 0x40:                                                # DS_SETFONT / DS_SHELLFONT
        pointsize, weight = struct.unpack_from("<HH", data, pos[0])
        italic, charset = data[pos[0] + 4], data[pos[0] + 5]
        pos[0] += 6
        face = read_sz_or_ord()
        print("            title=%s font %dpt weight %d italic %d charset %d face=%s"
              % (title, pointsize, weight, italic, charset, face))

    for _ in range(count):
        pos[0] = (pos[0] + 3) & ~3                                  # 每个控件项按 DWORD 对齐
        _, iex, istyle = struct.unpack_from("<III", data, pos[0])
        pos[0] += 12
        ix, iy, iw, ih = struct.unpack_from("<hhhh", data, pos[0])
        pos[0] += 8
        cid = struct.unpack_from("<I", data, pos[0])[0]                # 扩展模板里 id 占 4 字节
        pos[0] += 4
        cls, text = read_sz_or_ord(), read_sz_or_ord()
        extra = struct.unpack_from("<H", data, pos[0])[0]
        pos[0] += 2 + ((extra + 3) & ~3 if extra else 0)
        print("              id=%-5d class=%-22s %-36s (%d,%d %dx%d) style=%08x ex=%x"
              % (cid - (1 << 32) if cid & 0x80000000 else cid, cls, text, ix, iy, iw, ih, istyle, iex))
    print("            (parsed %d of %d bytes)" % (pos[0], len(data)))


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    dump(sys.argv[1])
