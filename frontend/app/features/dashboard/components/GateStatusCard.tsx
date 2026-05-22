import { subscribeRealtimeEvents } from "@/lib/realtime";
import { Lock, LockOpen } from "lucide-react";
import { type FC, useEffect, useState } from "react";

const API_BASE_URL = import.meta.env.VITE_API_URL;

export const GateStatusCard: FC = () => {
  const [locked, setLocked] = useState<boolean | null>(null);
  const [loading, setLoading] = useState(true);
  const [actionLoading, setActionLoading] = useState(false);

  async function fetchStatus() {
    try {
      setLoading(true);
      const res = await fetch(`${API_BASE_URL}/gate/status`);
      if (!res.ok) throw new Error(`HTTP ${res.status}`);
      const json = await res.json();
      setLocked(Boolean(json.locked));
    } catch {
      setLocked(null);
    } finally {
      setLoading(false);
    }
  }

  useEffect(() => {
    fetchStatus();
    const intervalId = window.setInterval(fetchStatus, 10000);

    const unsubscribe = subscribeRealtimeEvents((payload) => {
      if (
        typeof payload === "object" &&
        payload !== null &&
        "type" in payload &&
        (payload as { type?: string }).type === "gate.status"
      ) {
        const event = payload as { data?: { locked?: boolean } };
        if (event.data && typeof event.data.locked === "boolean") {
          setLocked(event.data.locked);
          setLoading(false);
        }
      }
    });

    return () => {
      window.clearInterval(intervalId);
      unsubscribe();
    };
  }, []);

  const toggleGate = async () => {
    if (locked === null || actionLoading) return;

    const desiredState = !locked;
    setActionLoading(true);
    try {
      const res = await fetch(`${API_BASE_URL}/gate/status`, {
        method: "PATCH",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ is_locked: desiredState }),
      });

      if (!res.ok) {
        throw new Error(`HTTP ${res.status}`);
      }

      setLocked(desiredState);
    } catch (error) {
      console.error("Failed to update gate status", error);
    } finally {
      setActionLoading(false);
    }
  };

  const statusLabel = loading
    ? "Memuat..."
    : locked == null
      ? "Tidak tersedia"
      : locked
        ? "Terkunci"
        : "Terbuka";
  const buttonLabel = actionLoading
    ? "Memproses..."
    : locked
      ? "Buka Kunci Gerbang"
      : "Kunci Gerbang";

  return (
    <div className="overflow-hidden rounded-2xl border border-slate-200 bg-white/90 shadow-sm">
      <div className="h-1 bg-indigo-500" />
      <div className="flex items-center justify-between p-5">
        <div>
          <p className="mb-1 text-sm font-medium text-slate-500">
            Status Gerbang
          </p>
          <h3 className="text-3xl font-bold text-slate-900">{statusLabel}</h3>
        </div>
        <div
          className={
            "flex h-12 w-12 items-center justify-center rounded-2xl " +
            (locked
              ? "bg-rose-50 text-rose-600"
              : "bg-emerald-50 text-emerald-700")
          }
        >
          {locked ? <Lock size={24} /> : <LockOpen size={24} />}
        </div>
      </div>
      <div className="border-t border-slate-100 p-5 pt-4">
        <button
          type="button"
          className="inline-flex w-full items-center justify-center rounded-lg bg-indigo-600 px-4 py-3 text-sm font-semibold text-white transition-colors hover:bg-indigo-500 disabled:cursor-not-allowed disabled:opacity-50"
          onClick={toggleGate}
          disabled={loading || locked === null || actionLoading}
        >
          {buttonLabel}
        </button>
      </div>
    </div>
  );
};
