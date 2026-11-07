#!/usr/bin/env python3
"""下载固定版本 ECDICT 并生成离线资源；仅使用 Python 标准库。"""

import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import sqlite3
import sys
import tempfile
import urllib.request


COMMIT = "39cfb9672c0906b63569e0453c2e6abfb9ab182a"
REPOSITORY = "https://github.com/skywind3000/ECDICT"
RAW_BASE = f"https://raw.githubusercontent.com/skywind3000/ECDICT/{COMMIT}"
# 来自固定 commit 的 GitHub Git Trees API；SHA1 包括 Git blob 头部。
UPSTREAM = {
    "ecdict.csv": (66009548, "0e527e22e0e0d22f012b0ed251a8dddd5891773b"),
    "LICENSE": (1063, "594da8a1009c6a9b96d0fe8d1689aa192cf187fe"),
}
RESOURCE_NAMES = ("ECDICT-LICENSE.txt", "ECDICT-SOURCE.json", "ECDICT.sqlite")
COLUMNS = ("word", "phonetic", "translation", "exchange")
HAN = re.compile("[\u3400-\u4dbf\u4e00-\u9fff\uf900-\ufaff\U00020000-\U000323af]")
LICENSE_NOTE = (
    "上游仓库以 MIT License 发布，但 README 说明数据混合来自 EDictAZ、考试词汇表、"
    "爬取资料、cdict、网友贡献等；仓库许可证不等于已逐条核实所有原始来源的授权。"
    "本项目未完成逐项授权审计；对外分发或商业使用前应另行核验相关权利。"
)
QUALITY_NOTE = (
    "使用基础版 ecdict.csv（非 stardict.7z 增强版）。数据可能包含错误、过时释义、"
    "专名、敏感或不当表达及缺失中文释义；不是权威审校词典。保留全部词头和所选记录的"
    "完整 phonetic、translation、exchange，不按词频筛选，不截断释义。"
)


def download_verified(name, destination):
    size, expected = UPSTREAM[name]
    blob_hash = hashlib.sha1(f"blob {size}\0".encode("ascii"))
    sha256 = hashlib.sha256()
    received = 0
    request = urllib.request.Request(
        f"{RAW_BASE}/{name}", headers={"User-Agent": "Dandan-ECDICT-builder"}
    )
    with urllib.request.urlopen(request, timeout=60) as response, destination.open("wb") as output:
        while chunk := response.read(1024 * 1024):
            received += len(chunk)
            if received > size:
                raise ValueError(f"{name} 超过固定版本大小")
            blob_hash.update(chunk)
            sha256.update(chunk)
            output.write(chunk)
    if received != size or blob_hash.hexdigest() != expected:
        raise ValueError(f"{name} 的 Git blob SHA1 校验失败，不生成资源")
    return {
        "url": f"{RAW_BASE}/{name}",
        "bytes": received,
        "git_blob_sha1": expected,
        "sha256": sha256.hexdigest(),
    }


def build_database(csv_path, database_path):
    stats = {"source_rows": 0, "duplicate_rows": 0, "chinese_replacements": 0}
    connection = sqlite3.connect(database_path)
    try:
        connection.execute(
            "CREATE TABLE entries (word TEXT PRIMARY KEY, phonetic TEXT NOT NULL, "
            "translation TEXT NOT NULL, exchange TEXT NOT NULL) WITHOUT ROWID"
        )
        connection.execute("PRAGMA user_version = 1")
        csv.field_size_limit(16 * 1024 * 1024)
        with connection, csv_path.open("r", encoding="utf-8-sig", newline="") as source:
            reader = csv.DictReader(source, strict=True)
            if reader.fieldnames is None or not set(COLUMNS).issubset(reader.fieldnames):
                raise ValueError("CSV 缺少必需的四列")
            for row in reader:
                if None in row or any(value is None for value in row.values()):
                    raise ValueError(f"CSV 第 {reader.line_num} 行列数不一致")
                word = row["word"].strip().lower().replace("’", "'")
                if not word:
                    raise ValueError(f"CSV 第 {reader.line_num} 行词头为空")
                values = (word, row["phonetic"], row["translation"], row["exchange"])
                stats["source_rows"] += 1
                inserted = connection.execute(
                    "INSERT OR IGNORE INTO entries VALUES (?, ?, ?, ?)", values
                ).rowcount
                if inserted:
                    continue
                stats["duplicate_rows"] += 1
                previous = connection.execute(
                    "SELECT translation FROM entries WHERE word = ?", (word,)
                ).fetchone()[0]
                # 固定 CSV 顺序；仅用有汉字的版本替换没有汉字的版本，其余保留首条。
                if HAN.search(values[2]) and not HAN.search(previous):
                    connection.execute(
                        "UPDATE entries SET phonetic = ?, translation = ?, exchange = ? WHERE word = ?",
                        (*values[1:], word),
                    )
                    stats["chinese_replacements"] += 1
        stats["entry_count"] = connection.execute("SELECT count(*) FROM entries").fetchone()[0]
        if not stats["entry_count"] or stats["entry_count"] != stats["source_rows"] - stats["duplicate_rows"]:
            raise ValueError("词条计数校验失败")
        if connection.execute("PRAGMA integrity_check").fetchall() != [("ok",)]:
            raise ValueError("SQLite 完整性校验失败")
        if tuple(row[1] for row in connection.execute("PRAGMA table_info(entries)")) != COLUMNS:
            raise ValueError("SQLite 表结构校验失败")
        if connection.execute("PRAGMA user_version").fetchone()[0] != 1:
            raise ValueError("SQLite 版本校验失败")
    finally:
        connection.close()
    return stats


def publish(staging, output, force):
    # 数据库最后发布，每个文件原子替换；普通失败回滚，备份无需复制大数据库。
    published = []
    backups = {}
    try:
        for name in RESOURCE_NAMES:
            target = output / name
            if force and os.path.lexists(target):
                backup = staging / (name + ".previous")
                os.link(target, backup, follow_symlinks=False)
                backups[name] = backup
        for name in RESOURCE_NAMES:
            target = output / name
            if force:
                os.replace(staging / name, target)
            else:
                # 原子拒绝覆盖，包括下载期间另一个进程创建的文件。
                os.link(staging / name, target)
            published.append(name)
    except BaseException:
        for name in reversed(published):
            if name in backups:
                os.replace(backups[name], output / name)
            else:
                (output / name).unlink()
        raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--output-dir", type=Path,
        default=Path(__file__).resolve().parents[1] / "Sources" / "Dandan" / "Resources",
        help="资源输出目录（默认 Sources/Dandan/Resources）",
    )
    parser.add_argument("--force", action="store_true", help="显式允许替换已有三项资源")
    args = parser.parse_args()
    output = args.output_dir.resolve()
    output.mkdir(parents=True, exist_ok=True)
    existing = [name for name in RESOURCE_NAMES if os.path.lexists(output / name)]
    if existing and not args.force:
        parser.error("已有资源，拒绝覆盖；确认后使用 --force：" + ", ".join(existing))
    if any((output / name).is_dir() for name in existing):
        parser.error("目标资源路径为目录，拒绝替换")
    staging = Path(tempfile.mkdtemp(prefix=".ecdict-", dir=output))
    try:
        sources = {
            name: download_verified(name, staging / name)
            for name in UPSTREAM
        }
        stats = build_database(staging / "ecdict.csv", staging / "ECDICT.sqlite")
        license_text = (staging / "LICENSE").read_text(encoding="utf-8")
        (staging / "ECDICT-LICENSE.txt").write_text(
            license_text + "\n\n蛋蛋翻译数据来源及使用提示\n"
            + f"来源：{REPOSITORY}\n固定提交：{COMMIT}\n"
            + LICENSE_NOTE + "\n" + QUALITY_NOTE + "\n",
            encoding="utf-8",
        )
        metadata = {
            "repository": REPOSITORY,
            "commit": COMMIT,
            "commit_api_url": f"https://api.github.com/repos/skywind3000/ECDICT/commits/{COMMIT}",
            "tree_api_url": "https://api.github.com/repos/skywind3000/ECDICT/git/trees/503a5cb0f00e55282212343d7b863f52033ee14d",
            "provenance_url": f"{RAW_BASE}/README.md",
            "sources": sources,
            "schema_version": 1,
            "columns": list(COLUMNS),
            **stats,
            "normalization": "word.strip().lower()，弯撇号 U+2019 转为 ASCII 撇号",
            "duplicate_policy": "按固定 CSV 顺序优先含汉字的 translation；同优先级保留首条完整记录",
            "translation_policy": "完整保留，字面量 \\n 留给客户端转换为换行",
            "upstream_license": "MIT",
            "license_risk": LICENSE_NOTE,
            "data_quality": QUALITY_NOTE,
        }
        (staging / "ECDICT-SOURCE.json").write_text(
            json.dumps(metadata, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
        )
        try:
            publish(staging, output, args.force)
        except BaseException:
            # 若回滚本身失败，保留备份供恢复；CSV 始终删除。
            if any(staging.glob("*.previous")):
                (staging / "ecdict.csv").unlink(missing_ok=True)
                print(f"发布失败；恢复备份保留在 {staging}", file=sys.stderr)
                staging = None
            raise
    finally:
        if staging is not None:
            shutil.rmtree(staging)
    print(f"已生成 {stats['entry_count']} 条词条：{output}")
    print(json.dumps(stats, ensure_ascii=False, sort_keys=True))


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, csv.Error, sqlite3.Error) as error:
        print(f"生成失败：{error}", file=sys.stderr)
        sys.exit(1)
