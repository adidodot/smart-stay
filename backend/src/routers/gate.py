import asyncio

from database import DBSession
from fastapi import APIRouter, Body, HTTPException, status
from models import Gate
from sqlalchemy import select, update
from ws import manager

router = APIRouter(
    prefix="/gate",
    tags=["Gate"],
)


@router.patch(
    path="/status",
    description="Update status penguncian gerbang berdasarkan sensor fisik ESP32.",
)
async def update_gate_status(
    db: DBSession, is_locked: bool = Body(..., embed=True)
) -> dict[str, bool]:
    """
    Update status kunci gerbang.

    Args:
        db: Database session.
        is_locked: Status kunci gerbang (True = terkunci, False = terbuka).

    Returns:
        dict dengan field 'locked' yang menunjukkan status terbaru.

    Raises:
        HTTPException: Jika gerbang tidak ditemukan atau update gagal.
    """
    try:
        # Verify gate exists
        gate: Gate | None = db.execute(select(Gate).limit(1)).scalar_one_or_none()

        if not gate:
            raise HTTPException(
                status_code=status.HTTP_404_NOT_FOUND,
                detail="Gerbang tidak ditemukan dalam sistem.",
            )

        # Update gate status
        stmt = update(Gate).values(locked=is_locked)
        db.execute(stmt)
        db.commit()

        # Broadcast gate status update to connected websocket clients
        try:
            asyncio.create_task(
                manager.broadcast_json(
                    {"type": "gate.status", "data": {"locked": is_locked}}
                )
            )
        except Exception:
            # non-fatal: ignore broadcast errors
            pass

        return {"locked": is_locked}
    except HTTPException:
        raise
    except Exception as e:
        db.rollback()
        raise HTTPException(
            status_code=status.HTTP_500_INTERNAL_SERVER_ERROR,
            detail=f"Gagal mengupdate status gerbang: {str(e)}",
        )


@router.get(
    path="/status",
    description="Ambil status penguncian gerbang saat ini.",
)
async def get_gate_status(db: DBSession) -> dict[str, bool]:
    try:
        gate: Gate | None = db.execute(select(Gate).limit(1)).scalar_one_or_none()
        if not gate:
            raise HTTPException(
                status_code=status.HTTP_404_NOT_FOUND,
                detail="Gerbang tidak ditemukan dalam sistem.",
            )
        return {"locked": gate.locked}
    except HTTPException:
        raise
    except Exception as e:
        raise HTTPException(
            status_code=status.HTTP_500_INTERNAL_SERVER_ERROR,
            detail=f"Gagal mengambil status gerbang: {str(e)}",
        )
