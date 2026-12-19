"""LookDev checks run against files read back from disk."""
import json
import struct
import wave
from collections import Counter
from pathlib import Path

from PIL import Image
from pydantic import ValidationError

from schemas import AssetManifest, AssetQAIssue, AssetQAReport, EcoEntityConfig
from validator_and_id import ASSET_TYPES, valid_reference, validate_entities

RATES = {22050, 24000, 44100, 48000}
MAX_BYTES = 5 * 1024 * 1024


def problem(path, code, message):
    return AssetQAIssue(path=str(path), code=code, message=message)


def validate_texture(path: str | Path) -> list[AssetQAIssue]:
    path = Path(path)
    issues = []
    if not path.name.startswith("T_Eco_") or path.suffix.lower() != ".png":
        issues.append(problem(path.name, "texture_name", "贴图应命名为 T_Eco_*.png"))
    if not path.is_file():
        return issues + [problem(path.name, "missing", "贴图不存在")]
    try:
        with Image.open(path) as im:
            if im.format != "PNG":
                issues.append(problem(path.name, "png", "文件内容不是 PNG"))
            if any(n > 1024 or n <= 0 or n & (n - 1) for n in im.size):
                issues.append(problem(path.name, "resolution", f"{im.size} 宽高须为 2 的幂且不超过 1024"))
            if im.mode not in {"RGB", "RGBA"}:
                issues.append(problem(path.name, "color", f"{im.mode} 应为 RGB 或 RGBA"))
            im.verify()
        if not issues:
            with Image.open(path) as im:
                im.load()
    except (OSError, ValueError, SyntaxError, Image.DecompressionBombError, struct.error):
        issues.append(problem(path.name, "invalid_image", "贴图无法解码或校验失败"))
    return issues


def pcm_format_ok(path: Path) -> bool:
    """wave rounds bit depths up to whole bytes. Inspect the actual fmt chunk too."""
    with path.open("rb") as stream:
        stream.seek(12)
        while header := stream.read(8):
            tag, size = struct.unpack("<4sI", header)
            if tag == b"fmt ":
                fmt, channels, rate, byte_rate, block, bits = struct.unpack("<HHIIHH", stream.read(16))
                return (fmt == 1 and bits == 16 and block == channels * 2
                        and byte_rate == rate * block)
            stream.seek(size + (size % 2), 1)
    return False


def validate_audio(path: str | Path) -> list[AssetQAIssue]:
    path = Path(path)
    issues = []
    if not path.name.startswith("S_Eco_") or path.suffix.lower() != ".wav":
        issues.append(problem(path.name, "audio_name", "音频应命名为 S_Eco_*.wav"))
    if not path.is_file():
        return issues + [problem(path.name, "missing", "音频不存在")]
    if path.stat().st_size > MAX_BYTES:
        return issues + [problem(path.name, "size", "音频超过 5 MB")]
    try:
        with wave.open(str(path), "rb") as wav:
            rate, count = wav.getframerate(), wav.getnframes()
            if wav.getcomptype() != "NONE" or wav.getsampwidth() != 2 or not pcm_format_ok(path):
                issues.append(problem(path.name, "pcm", "要求 16-bit PCM"))
            if rate not in RATES:
                issues.append(problem(path.name, "rate", f"采样率 {rate} Hz 超出允许集合"))
            if not rate or not 0.1 < count / rate <= 15:
                issues.append(problem(path.name, "duration", "时长需在 (0.1, 15] 秒"))
            expected = count * wav.getsampwidth() * wav.getnchannels()
            if expected > MAX_BYTES or len(wav.readframes(count)) != expected:
                issues.append(problem(path.name, "truncated", "音频数据不完整"))
    except (OSError, EOFError, ValueError, wave.Error, struct.error, RuntimeError):
        issues.append(problem(path.name, "invalid_wav", "无法解码 PCM WAV"))
    return issues


def run_asset_qa(directory: str | Path, table_name="DT_EcoEntities.json") -> AssetQAReport:
    root = Path(directory).resolve()
    issues, rows = [], []
    if not table_name.startswith("DT_Eco") or Path(table_name).name != table_name:
        issues.append(problem(table_name, "table_name", "DataTable 应以 DT_Eco 开头"))
    try:
        raw = json.loads((root / Path(table_name).name).read_text(encoding="utf-8-sig"))
        if not isinstance(raw, list) or not raw:
            raise ValueError("DataTable 必须是非空数组")
        for idx, row in enumerate(raw):
            if not isinstance(row, dict) or row.pop("Name", None) != row.get("EntityId"):
                issues.append(problem(idx, "row_name", "Name 必须与 EntityId 相同"))
                continue
            rows.append(EcoEntityConfig.model_validate(row))
        for err in validate_entities(rows, require_assets=True).issues:
            issues.append(AssetQAIssue(**err.model_dump()))
    except (OSError, ValueError) as exc:
        issues.append(problem(table_name, "invalid_table", str(exc)))

    manifest = AssetManifest()
    try:
        manifest = AssetManifest.model_validate_json((root / "AssetManifest.json").read_bytes())
    except (OSError, ValidationError) as exc:
        issues.append(problem("AssetManifest.json", "invalid_manifest", str(exc)))

    # Compare a multiset of complete bindings. A set of paths misses swapped dialogue files.
    expected, actual = Counter(), Counter()
    for row in rows:
        expected[("Texture", row.EntityId, "", row.PortraitTexture)] += 1
        for line in row.Dialogues:
            expected[("Audio", row.EntityId, line.DialogueKey, line.AudioAsset)] += 1

    for entry in manifest.assets:
        actual[(entry.kind, entry.entity_id, entry.dialogue_key, entry.ue_path)] += 1
        folder, _, ext = ASSET_TYPES[entry.kind]
        stem = entry.ue_path.rsplit(".", 1)[-1]
        if (not valid_reference(entry.ue_path, entry.kind)
                or entry.file != f"{folder}/{stem}{ext}"
                or not (root / entry.file).resolve().is_relative_to(root)):
            issues.append(problem(entry.file, "manifest_path", "清单文件名、目录或软引用不匹配"))
            continue
        check = validate_texture if entry.kind == "Texture" else validate_audio
        issues.extend(check(root / entry.file))

    for code, delta in (("missing_binding", expected - actual), ("extra_binding", actual - expected)):
        for (kind, owner, key, ref), count in delta.items():
            issues.append(problem(ref, code, f"{owner} {kind} {key} 与清单相差 {count} 项"))
    counts = Counter(a.kind for a in manifest.assets)
    report = AssetQAReport(passed=not issues, textures=counts["Texture"], audio=counts["Audio"],
                           references=expected.total(), issues=issues)
    report.save(root / "AssetQAReport.json")
    return report
