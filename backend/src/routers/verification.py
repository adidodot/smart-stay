import asyncio
from datetime import datetime, timezone
from decimal import Decimal
from pathlib import Path
from threading import Lock
from typing import cast
from uuid import UUID, uuid4

import httpx
import numpy as np
from config import settings
from database import DBSession
from fastapi import APIRouter, Body, HTTPException, status
from models import AccessLog, AccessMethodEnum, FaceEmbedding
from schemas import VerificationResponse
from sqlalchemy import select
from utils import decode_image_from_buffer, extract_embedding, save_image_to_disk
from ws import access_log_event, manager

router: APIRouter = APIRouter(
    prefix="/verification",
    tags=["Verification"],
)


class RFIDCaptureState:
    """Thread-safe storage untuk RFID capture state. Mencegah race conditions pada concurrent requests."""

    def __init__(self) -> None:
        self._lock: Lock = Lock()
        self._event_id: int = 0
        self._uid: str | None = None
        self._captured_at: datetime | None = None

    def capture(self, uid: str) -> dict[str, int | str | None]:
        """Catat UID RFID dan kembalikan response dengan event_id yang ter-increment."""
        with self._lock:
            self._event_id += 1
            self._uid = uid
            self._captured_at = datetime.now(timezone.utc)
            return self._build_response()

    def get_latest(self, after_event_id: int) -> dict[str, int | str | None]:
        """Ambil latest capture jika event_id lebih baru dari after_event_id."""
        with self._lock:
            if self._event_id <= after_event_id:
                return {"event_id": self._event_id, "uid": None, "captured_at": None}
            return self._build_response()

    def _build_response(self) -> dict[str, int | str | None]:
        """Build response dict dengan state terkini (harus dipanggil dengan lock terjaga)."""
        return {
            "event_id": self._event_id,
            "uid": self._uid,
            "captured_at": self._captured_at.isoformat() if self._captured_at else None,
        }


rfid_state: RFIDCaptureState = RFIDCaptureState()


async def broadcast_access_log(access_log: AccessLog) -> None:
    """Broadcast access log event ke websocket; gagal broadcast tidak mengganggu request utama."""
    try:
        log_dict = {
            "id": str(access_log.id),
            "resident_id": (
                str(access_log.resident_id) if access_log.resident_id else None
            ),
            "method": access_log.method.value,
            "granted": bool(access_log.granted),
            "similarity": float(access_log.similarity),
            "image_path": access_log.image_path,
            "source_device_id": access_log.source_device_id,
            "source_log_id": access_log.source_log_id,
            "created_at": access_log.created_at.isoformat(),
        }
        await manager.broadcast_json(access_log_event(log_dict))
    except Exception:
        pass


async def fetch_esp32_cam_image() -> bytes:
    """Ambil image dari ESP32-CAM dengan retry singkat agar tidak mudah gagal saat koneksi fluktuatif."""
    last_error: Exception | None = None

    for attempt in range(2):
        async with httpx.AsyncClient() as client:
            try:
                resp = await client.get(settings.esp32_cam_url, timeout=5.0)

                if resp.status_code == 200:
                    return resp.content

                last_error = HTTPException(status_code=status.HTTP_502_BAD_GATEWAY)
            except httpx.TimeoutException as exc:
                last_error = exc
            except httpx.RequestError as exc:
                last_error = exc

        if attempt == 0:
            await asyncio.sleep(0.2)

    if isinstance(last_error, HTTPException):
        raise HTTPException(
            status_code=status.HTTP_502_BAD_GATEWAY,
            detail="ESP32-CAM merespons tetapi statusnya tidak valid.",
        )

    raise HTTPException(
        status_code=status.HTTP_503_SERVICE_UNAVAILABLE,
        detail="Tidak dapat terhubung ke ESP32-CAM.",
    )


@router.post(
    path="/face",
    description="Endpoint untuk verifikasi wajah dengan penyimpanan log citra pada kolom image_path.",
    response_model=VerificationResponse,
)
async def verify_by_face(db: DBSession) -> VerificationResponse:
    """
    Verifikasi wajah menggunakan image dari ESP32 camera.
    Mengekstraksi embedding dan membandingkan dengan database.
    """
    similarity_score: float = 0.0
    resident_id: UUID | None = None
    raw_image: np.ndarray | None = None
    saved_image_path: str | None = None
    upload_dir: Path = Path(settings.face_verification_upload_dir)

    # Ambil image dari camera
    try:
        camera_buffer = await fetch_esp32_cam_image()
        raw_image = decode_image_from_buffer(camera_buffer)

        filename: str = f"face_{uuid4().hex}.jpg"
        saved_image_path = save_image_to_disk(raw_image, upload_dir, filename)
    except HTTPException:
        raise
    except Exception:
        raise HTTPException(status_code=status.HTTP_500_INTERNAL_SERVER_ERROR)

    # Ekstraksi embedding dan cari matching resident
    try:
        query_embedding: list[float] = extract_embedding(raw_image)

        stmt = (
            select(
                FaceEmbedding.resident_id,
                (1 - FaceEmbedding.embedding.cosine_distance(query_embedding)).label(
                    "sim"
                ),
            )
            .order_by(FaceEmbedding.embedding.cosine_distance(query_embedding))
            .limit(1)
        )
        result = db.execute(stmt).first()
        if result:
            resident_id = cast(UUID, result.resident_id)
            similarity_score = float(result.sim)
    except HTTPException:
        raise
    except Exception:
        # Lanjutkan dengan similarity_score = 0.0 (rejection)
        pass

    is_granted: bool = similarity_score >= settings.deepface_threshold

    event_time = datetime.now(timezone.utc)
    access_log = AccessLog(
        resident_id=resident_id if is_granted else None,
        method=AccessMethodEnum.FACE_RECOGNITION,
        granted=is_granted,
        similarity=Decimal(f"{max(0.0, similarity_score * 100):.2f}"),
        image_path=saved_image_path,
        created_at=event_time,
        updated_at=event_time,
    )

    db.add(access_log)
    try:
        db.flush()
        db.commit()
    except Exception:
        db.rollback()
        if saved_image_path and Path(saved_image_path).exists():
            try:
                Path(saved_image_path).unlink()
            except Exception:
                pass
        raise HTTPException(status_code=status.HTTP_500_INTERNAL_SERVER_ERROR)

    await broadcast_access_log(access_log)
    return VerificationResponse(
        granted=is_granted,
        method=AccessMethodEnum.FACE_RECOGNITION,
        resident_id=resident_id if is_granted else None,
        similarity=Decimal(f"{max(0.0, similarity_score * 100):.2f}"),
        message="Akses diterima" if is_granted else "Wajah tidak dikenali",
    )


@router.post(
    path="/rfid/capture",
    description="Endpoint untuk menyimpan UID RFID terakhir hasil mode baca pada perangkat.",
)
async def capture_rfid_uid(
    rfid_code: str = Body(..., embed=True)
) -> dict[str, int | str | None]:
    """Catat RFID UID terakhir dengan thread-safe manner."""
    uid: str = rfid_code.strip().upper()
    if not uid:
        raise HTTPException(
            status_code=status.HTTP_400_BAD_REQUEST,
            detail="rfid_code tidak boleh kosong.",
        )

    return rfid_state.capture(uid)


@router.get(
    path="/rfid/capture/latest",
    description="Endpoint untuk mengambil UID RFID terakhir untuk kebutuhan auto-fill form pendaftaran penghuni.",
)
async def get_latest_captured_rfid(
    after_event_id: int = 0,
) -> dict[str, int | str | None]:
    """Ambil latest RFID capture state dengan thread-safe manner."""
    return rfid_state.get_latest(after_event_id)
