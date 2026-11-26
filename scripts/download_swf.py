#!/usr/bin/env python3
"""下载活动 SWF 文件。"""
import argparse
import http.client
import sys
import urllib.request
from pathlib import Path

if __package__:
    from ._safe_io import atomic_output, read_response
else:
    from _safe_io import atomic_output, read_response

BASE_URL = "http://enter.wanwan4399.com/bin-debug/"
DEFAULT_OUTPUT_DIR = Path(__file__).resolve().parents[1] / "swf_cache"
DEFAULT_SWF_PATH = "assets/activity/201403/Active20140320ET/ETMain.swf"
DEFAULT_SWF_NAME = "PanshiYutianhuo.swf"
MAX_SWF_BYTES = 64 * 1024 * 1024
SWF_HEADER_SIZE = 8
DOWNLOAD_TIMEOUT = 30


def download_swf(url_path, output_name=None, output_dir=DEFAULT_OUTPUT_DIR):
    """下载 SWF；失败时不覆盖已有的缓存。"""
    if not url_path or url_path == "0":
        print(f"FAIL 无效 URL: {url_path!r}", file=sys.stderr)
        return False

    url = BASE_URL + url_path
    if output_name is None:
        output_name = url_path.rsplit("/", 1)[-1]
    if not output_name or output_name in {".", ".."} or any(c in output_name for c in "/\\:"):
        print(f"FAIL 无效文件名: {output_name!r}", file=sys.stderr)
        return False
    output_path = Path(output_dir) / output_name

    print(f"下载: {url}")
    print(f"保存: {output_path}")
    try:
        request = urllib.request.Request(url, headers={
            "User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36",
        })
        with urllib.request.urlopen(request, timeout=DOWNLOAD_TIMEOUT) as response:
            data = read_response(response, MAX_SWF_BYTES)
        if len(data) < SWF_HEADER_SIZE or data[:3] not in {b"FWS", b"CWS", b"ZWS"}:
            raise ValueError("响应不是 SWF 文件")

        output_path.parent.mkdir(parents=True, exist_ok=True)
        with atomic_output(output_path, "wb") as stream:
            stream.write(data)
    except (OSError, ValueError, http.client.HTTPException) as exc:
        print(f"FAIL 下载失败: {exc}", file=sys.stderr)
        return False

    print(f"OK 成功 ({len(data)} 字节)")
    return True


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("url_path", nargs="?", help="相对 bin-debug/ 的 SWF 路径")
    parser.add_argument("output_name", nargs="?", help="输出文件名")
    parser.add_argument("--output-dir", type=Path, default=DEFAULT_OUTPUT_DIR,
                        help="缓存目录（默认：仓库下的 swf_cache）")
    args = parser.parse_args(argv)
    url_path = DEFAULT_SWF_PATH if args.url_path is None else args.url_path
    output_name = DEFAULT_SWF_NAME if args.url_path is None else args.output_name
    return 0 if download_swf(url_path, output_name, args.output_dir) else 1


if __name__ == "__main__":
    sys.exit(main())
