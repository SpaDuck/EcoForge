"""Provider adapters and deterministic file-to-UE bindings."""
import asyncio
import hashlib
import math
import re
import subprocess
import sys
import wave
from abc import ABC, abstractmethod
from array import array
from pathlib import Path
from tempfile import TemporaryDirectory

from portraits import render_portrait
from schemas import GENERATED, AssetManifest, AssetManifestEntry, EcoDialogueEntry, EcoEntityConfig
from validator_and_id import ASSET_TYPES

RATE = 48_000


class AudioProvider(ABC):
    @abstractmethod
    def generate(self, line: EcoDialogueEntry, output: Path) -> None:
        """Write a PCM WAV for the supplied line or raise a provider error."""


class SyntheticToneAudioProvider(AudioProvider):
    """Offline cues with attack/release envelopes and distinct melodic contours."""
    def generate(self, line, output):
        notes = {
            "alert": (784, 523, 784, 523),
            "greet": (392, 494, 587, 784),
            "rain": (659, 587, 494, 392),
        }.get(line.DialogueKey.casefold(), (523, 659, 784))
        samples = array("h")
        for hz in notes:
            length = int(RATE * (0.16 if line.DialogueKey.casefold() == "alert" else 0.235))
            for n in range(length):
                phase = math.tau * hz * n / RATE
                envelope = min(1, n / 720, (length - n) / 3200)
                samples.append(round(10600 * envelope * (math.sin(phase) + .15*math.sin(2*phase))))
            samples.extend([0] * 1920)
        if sys.byteorder != "little":
            samples.byteswap()
        with wave.open(str(output), "wb") as wav:
            wav.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
            wav.writeframes(samples.tobytes())


class EdgeTTSAudioProvider(AudioProvider):
    def __init__(self, timeout=12):
        self.timeout = timeout

    async def _save(self, line, mp3):
        import edge_tts
        speaker = edge_tts.Communicate(line.Text, voice=line.VoiceId)
        await asyncio.wait_for(speaker.save(str(mp3)), timeout=self.timeout)

    def generate(self, line, output):
        import imageio_ffmpeg
        with TemporaryDirectory(dir=output.parent) as temp:
            mp3 = Path(temp) / "speech.mp3"
            asyncio.run(self._save(line, mp3))
            subprocess.run(
                [imageio_ffmpeg.get_ffmpeg_exe(), "-nostdin", "-loglevel", "error", "-y",
                 "-i", str(mp3), "-vn", "-ar", str(RATE), "-ac", "1", "-c:a", "pcm_s16le", str(output)],
                capture_output=True, check=True, timeout=20,
                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            with wave.open(str(output), "rb") as wav:
                if (wav.getframerate(), wav.getnchannels(), wav.getsampwidth()) != (RATE, 1, 2) or not wav.getnframes():
                    raise ValueError("FFmpeg WAV 格式错误")


class ImageProvider(ABC):
    @abstractmethod
    def generate(self, entity: EcoEntityConfig, output: Path) -> None:
        """Write the entity's portrait as a PNG."""


class ProceduralPortraitProvider(ImageProvider):
    def generate(self, entity, output):
        render_portrait(entity).save(output, format="PNG")


class OpenAIImageProvider(ImageProvider):
    """Extension point for prompt generation and API image normalization."""
    def generate(self, entity, output):
        raise NotImplementedError("尚未接入远程图像生成")


class MotionProvider(ABC):
    @abstractmethod
    def generate(self, entity: EcoEntityConfig, action: str, skeleton: Path, output: Path) -> Path:
        """Generate an animation clip for action, retarget to skeleton and return an FBX path."""


class MeshProvider(ABC):
    @abstractmethod
    def generate(self, entity: EcoEntityConfig, portrait: Path, output: Path) -> Path:
        """Build a mesh from the entity and portrait, returning an importable FBX or GLB path."""


def binding(row, kind, line=None):
    folder, prefix, ext = ASSET_TYPES[kind]
    stem = prefix + row.EntityId.removeprefix("ECO_")
    if line:
        key = line.DialogueKey
        if not re.fullmatch("[A-Za-z0-9_]{1,48}", key):
            key = "Key_" + hashlib.sha256(key.encode()).hexdigest()[:16]
        stem += "_" + key
    return f"{folder}/{stem}{ext}", f"{GENERATED}/{folder}/{stem}.{stem}"


def generate_media(entities: list[EcoEntityConfig], directory: Path,
                   audio: AudioProvider, image: ImageProvider | None = None) -> AssetManifest:
    """Assign all soft references locally. Never use model-supplied paths for disk I/O."""
    image = image or ProceduralPortraitProvider()
    manifest = AssetManifest()
    for folder, _, _ in ASSET_TYPES.values():
        (directory / folder).mkdir(parents=True, exist_ok=True)
    for row in entities:
        file, row.PortraitTexture = binding(row, "Texture")
        image.generate(row, directory / file)
        manifest.assets.append(AssetManifestEntry(
            kind="Texture", entity_id=row.EntityId, file=file, ue_path=row.PortraitTexture,
            provider=type(image).__name__))
        for line in row.Dialogues:
            file, line.AudioAsset = binding(row, "Audio", line)
            provider, reason = audio, ""
            try:
                provider.generate(line, directory / file)
            except Exception as exc:
                if not isinstance(audio, EdgeTTSAudioProvider):
                    raise
                reason = f"EdgeTTS: {type(exc).__name__}"
                provider = SyntheticToneAudioProvider()
                provider.generate(line, directory / file)
            manifest.assets.append(AssetManifestEntry(
                kind="Audio", entity_id=row.EntityId, dialogue_key=line.DialogueKey, file=file,
                ue_path=line.AudioAsset, provider=type(provider).__name__, fallback_reason=reason))
    manifest.save(directory / "AssetManifest.json")
    return manifest
