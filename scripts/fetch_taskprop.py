#!/usr/bin/env python3
"""下载并解压 taskprop 任务节点文件（皇城危机等剧情任务的内容来源）

关键点：远程文件名没有 .xml 后缀。AS3 侧 PropertyPool.getTaskProps 用
    assets/taskprop/<dialogId / 1000 >> 0> + "0"
拼出组号，再直接请求该名字；带 .xml 一律 404。

组号与任务的对应关系（组号 = 任务号，taskinfo.xml 里的 task id）：
    2001000  皇城危机（8 个子任务：2001001~2001008）
    2002000  长安城支线
    2005000  五指山顶支线
    4006000  八卦灵盘
    1002000  资源探索
    1003000  捕捉的诀窍

用法：
    python3 scripts/fetch_taskprop.py               # 下载默认组
    python3 scripts/fetch_taskprop.py 2001000 2002000
"""
import http.client
import re
import sys
import urllib.request
import xml.etree.ElementTree as ET
import zlib
from pathlib import Path

if __package__:
    from ._safe_io import atomic_output, read_response
else:
    from _safe_io import atomic_output, read_response

BASE_URL = "http://enter.wanwan4399.com/bin-debug/assets/taskprop/"
OUTPUT_DIR = Path(__file__).resolve().parents[1] / "swf_cache"
MAX_RESPONSE_BYTES = 8 * 1024 * 1024
MAX_XML_BYTES = 32 * 1024 * 1024
DOWNLOAD_TIMEOUT = 20

# 默认下载的任务组；可按需在命令行覆盖
DEFAULT_GROUPS = ["2001000", "2002000", "2005000", "4006000", "1002000", "1003000"]


def try_download(group):
    """下载单个任务组；远程不带扩展名。"""
    url = BASE_URL + group
    print(f"尝试: {url}")
    headers = {
        "User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
                      "AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120 Safari/537.36"
    }
    request = urllib.request.Request(url, headers=headers)
    with urllib.request.urlopen(request, timeout=DOWNLOAD_TIMEOUT) as response:
        return read_response(response, MAX_RESPONSE_BYTES)


def decompress_if_needed(data):
    """接受完整的 zlib 数据或原始 XML；两者都必须通过 XML 验证。"""
    decoder = zlib.decompressobj()
    try:
        xml = decoder.decompress(data, MAX_XML_BYTES + 1)
    except zlib.error:
        xml = data
    else:
        if not decoder.eof or decoder.unused_data:
            raise ValueError("zlib 数据不完整、过大或包含尾随数据")

    if len(xml) > MAX_XML_BYTES:
        raise ValueError(f"XML 超过 {MAX_XML_BYTES} 字节")
    root = ET.fromstring(xml)
    dialogs = root.findall("dialog")
    if root.tag != "node" or not dialogs:
        raise ValueError("预期包含 dialog 节点的 taskprop XML")
    dialog_ids = [dialog.get("id", "") for dialog in dialogs]
    if any(not re.fullmatch(r"[0-9]+", ident) for ident in dialog_ids):
        raise ValueError("taskprop XML 含有无效的 dialog id")
    if len({int(ident) for ident in dialog_ids}) != len(dialog_ids):
        raise ValueError("taskprop XML 含有重复的 dialog id")
    return xml


def main(argv=None):
    groups = (sys.argv[1:] if argv is None else argv) or DEFAULT_GROUPS
    failed = False
    for group in groups:
        try:
            if not re.fullmatch(r"[0-9]+", group):
                raise ValueError("任务组必须是数字")
            raw = try_download(group)
            xml = decompress_if_needed(raw)

            # 两份数据均写入临时文件后才发布；XML 最后替换，保住调用方原有输入。
            OUTPUT_DIR.mkdir(parents=True, exist_ok=True)
            with atomic_output(OUTPUT_DIR / f"taskprop_{group}.xml", "wb") as xml_stream:
                with atomic_output(OUTPUT_DIR / f"taskprop_{group}.bin", "wb") as bin_stream:
                    xml_stream.write(xml)
                    xml_stream.flush()
                    bin_stream.write(raw)
        except (OSError, ValueError, LookupError, http.client.HTTPException, ET.ParseError) as exc:
            print(f"FAIL 任务组 {group}: {exc}", file=sys.stderr)
            failed = True
            continue
        print(f"OK 已保存: taskprop_{group}.bin / .xml")

    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
