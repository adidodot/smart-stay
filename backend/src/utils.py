import os
import time
from datetime import datetime, timedelta, timezone
from functools import lru_cache
from logging import getLogger
from pathlib import Path
from typing import Any, cast
from uuid import UUID

import bcrypt
import cv2
import httpx
import jwt
import numpy as np
from config import settings
from database import DBSession
from deepface import DeepFace
from fastapi import Depends, HTTPException, UploadFile, status
from fastapi.security import HTTPAuthorizationCredentials, HTTPBearer
from models import AccessLog, AccessMethodEnum, Admin
from sqlalchemy import desc, select

logger = getLogger(__name__)


def hash_password(password: str) -> str:
    """Hash plain-text password menggunakan bcrypt dan mengembalikan string ter-enkode."""
    hashed = bcrypt.hashpw(password.encode("utf-8"), bcrypt.gensalt())
    return hashed.decode("utf-8")


def verify_password(plain_password: str, hashed_password: str) -> bool:
    """Verifikasi password plain dengan hash bcrypt yang tersimpan."""
    try:
        return bcrypt.checkpw(
            plain_password.encode("utf-8"), hashed_password.encode("utf-8")
        )
    except Exception:
        return False


def validate_image_upload(file: UploadFile) -> None:
    """Validasi ukuran file dan ekstensi gambar dari form data."""
    filename: str = file.filename or ""
    extension: str = filename.split(".")[-1].lower() if "." in filename else ""
    allowed: list[str] = settings.allowed_extensions.split(",")

    if extension not in allowed:
        raise HTTPException(
            status_code=status.HTTP_400_BAD_REQUEST,
            detail=f"Ekstensi file tidak diizinkan. Gunakan: {settings.allowed_extensions}.",
        )

    file.file.seek(0, os.SEEK_END)
    file_size: int = file.file.tell()
    file.file.seek(0)

    if file_size > settings.max_file_size_mb * 1024 * 1024:
        raise HTTPException(
            status_code=status.HTTP_413_CONTENT_TOO_LARGE,
            detail=f"Ukuran file terlalu besar. Maksimal {settings.max_file_size_mb}MB.",
        )


def decode_image_from_buffer(buffer: bytes) -> np.ndarray:
    """Mendekode buffer bytes menjadi matriks numpy OpenCV."""
    file_bytes: np.ndarray = np.frombuffer(buffer, np.uint8)
    image: np.ndarray | None = cv2.imdecode(file_bytes, cv2.IMREAD_COLOR)

    if image is None:
        raise HTTPException(
            status_code=status.HTTP_422_UNPROCESSABLE_ENTITY,
            detail="Gagal mendekode gambar dari buffer.",
        )
    return image


def read_upload_file_to_numpy(file: UploadFile) -> np.ndarray:
    """Mendekode UploadFile menjadi matriks numpy setelah validasi."""
    validate_image_upload(file)
    return decode_image_from_buffer(file.file.read())


def save_image_to_disk(image_data: np.ndarray, directory: Path, filename: str) -> str:
    """Menyimpan matriks numpy ke disk dan mengembalikan path relatif."""
    directory.mkdir(parents=True, exist_ok=True)
    target_path: Path = directory / filename
    success: bool = cv2.imwrite(str(target_path), image_data)

    if not success:
        raise IOError(f"Gagal menyimpan gambar ke {target_path}")
    return target_path.as_posix()


def extract_embedding(image_data: np.ndarray) -> list[float]:
    """Ekstraksi vector embedding menggunakan DeepFace."""
    logger.debug(
        f"[DEEPFACE] Starting embedding extraction, image shape={image_data.shape}"
    )
    try:
        logger.debug(
            "[DEEPFACE] Ensuring model is warmed up via get_deepface_model()..."
        )
        _ = get_deepface_model()

        logger.debug(
            f"[DEEPFACE] Calling DeepFace.represent() with model_name={settings.deepface_model}..."
        )
        results: list[dict[str, Any]] = cast(
            list[dict[str, Any]],
            DeepFace.represent(
                img_path=image_data,
                model_name=settings.deepface_model,
                enforce_detection=True,
                detector_backend=settings.deepface_detector,
                align=True,
                anti_spoofing=True,
            ),
        )

        if not results:
            logger.warning(f"[DEEPFACE] ✗ No faces detected in image")
            raise ValueError("Tidak ada wajah yang terdeteksi.")

        embedding = cast(list[float], results[0]["embedding"])
        logger.debug(
            f"[DEEPFACE] ✓ Embedding extracted successfully, dim={len(embedding)}"
        )
        return embedding
    except ValueError as val_err:
        logger.warning(f"[DEEPFACE] ValueError: {val_err}")
        raise HTTPException(
            status_code=status.HTTP_422_UNPROCESSABLE_ENTITY,
            detail=f"Gagal mengekstraksi wajah: {str(val_err)}",
        )
    except Exception as e:
        logger.error(
            f"[DEEPFACE] ✗ Unexpected error: {type(e).__name__}: {e}", exc_info=True
        )
        raise HTTPException(
            status_code=status.HTTP_422_UNPROCESSABLE_ENTITY,
            detail=f"Gagal mengekstraksi wajah: {str(e)}",
        )


@lru_cache(maxsize=1)
def get_deepface_model() -> Any:
    """Load model DeepFace sekali saja dan cache untuk request berikutnya."""
    logger.info(f"[DEEPFACE] Building model '{settings.deepface_model}'...")
    model = DeepFace.build_model(settings.deepface_model)
    logger.info(f"[DEEPFACE] ✓ Model built and cached successfully")
    return model


def warmup_deepface_model() -> None:
    """Preload model DeepFace saat startup agar request pertama lebih cepat."""
    logger.info(f"[DEEPFACE_WARMUP] Starting DeepFace model warmup...")
    try:
        logger.info(f"[DEEPFACE_WARMUP] Calling get_deepface_model()...")
        get_deepface_model()

        logger.info(f"[DEEPFACE_WARMUP] Creating dummy image (50x50) for warmup...")
        dummy_image = np.zeros((50, 50, 3), dtype=np.uint8)

        logger.info(
            f"[DEEPFACE_WARMUP] Calling DeepFace.represent() with dummy image..."
        )
        results = DeepFace.represent(
            img_path=dummy_image,
            model_name=settings.deepface_model,
            enforce_detection=False,  # Don't enforce for dummy
            detector_backend=settings.deepface_detector,
            align=False,
        )
        logger.info(
            f"[DEEPFACE_WARMUP] ✓ Warmup completed successfully, got {len(results)} result(s)"
        )
    except Exception as e:
        logger.warning(
            f"[DEEPFACE_WARMUP] Warning - Warmup failed (non-blocking): {type(e).__name__}: {e}"
        )
        # Jangan gagalkan startup jika model belum siap; request berikutnya tetap bisa mencoba lagi.


async def handle_suspicious_activity(
    db: DBSession,
    method: AccessMethodEnum,
    raw_image: np.ndarray | None = None,
) -> str | None:
    """
    Memeriksa 4 kegagalan sebelumnya. Jika total mencapai 5 kegagalan berturut-turut,
    simpan foto dari buffer atau ambil foto baru dari kamera.
    """
    stmt = select(AccessLog.granted).order_by(desc(AccessLog.created_at)).limit(4)
    last_logs: list[bool] = list(db.execute(stmt).scalars().all())

    if len(last_logs) == 4 and all(not g for g in last_logs):
        image_to_save: np.ndarray | None = raw_image

        if image_to_save is None:
            try:
                async with httpx.AsyncClient() as client:
                    resp = await client.get(settings.esp32_cam_url, timeout=3.0)
                    if resp.status_code == 200:
                        image_to_save = decode_image_from_buffer(resp.content)
            except Exception:
                return None

        if image_to_save is not None:
            filename: str = f"suspicious_{method.value}_{int(time.time())}.jpg"
            save_dir: Path = Path(settings.suspicious_verification_upload_dir)
            return save_image_to_disk(image_to_save, save_dir, filename)

    return None


def create_access_token(subject: str, expires_minutes: int | None = None) -> str:
    now = datetime.now(timezone.utc)
    expire = now + timedelta(
        minutes=expires_minutes or settings.access_token_expire_minutes
    )
    payload: dict[str, Any] = {
        "sub": subject,
        "iat": int(now.timestamp()),
        "exp": int(expire.timestamp()),
    }
    token = jwt.encode(
        payload, settings.jwt_secret_key, algorithm=settings.jwt_algorithm
    )
    # PyJWT returns str in newer versions
    if isinstance(token, bytes):
        token = token.decode()
    return token


def decode_access_token(token: str) -> dict[str, Any]:
    try:
        payload = jwt.decode(
            token, settings.jwt_secret_key, algorithms=[settings.jwt_algorithm]
        )
        return payload
    except jwt.ExpiredSignatureError:
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED, detail="Token expired"
        )
    except jwt.PyJWTError:
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED, detail="Invalid token"
        )


security = HTTPBearer()


async def get_current_admin(
    db: DBSession, credentials: HTTPAuthorizationCredentials = Depends(security)
) -> Admin:
    """Dependency untuk mendapatkan admin yang terautentikasi dari JWT token."""
    token = credentials.credentials
    payload = decode_access_token(token)
    admin_id_str = payload.get("sub")

    if not admin_id_str:
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED, detail="Invalid token payload"
        )

    try:
        admin_id = UUID(admin_id_str)
    except ValueError:
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED, detail="Invalid admin ID"
        )

    stmt = select(Admin).where(Admin.id == admin_id)
    admin = db.execute(stmt).scalar_one_or_none()

    if not admin:
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED, detail="Admin not found"
        )

    return admin
