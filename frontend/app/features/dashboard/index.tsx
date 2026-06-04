import { getDashboardData } from "@/features/dashboard/api";
import { Loader2, ServerOff } from "lucide-react";
import { type FC, useEffect, useState } from "react";
import { ActivityTable } from "./components/ActivityTable";
import { CameraStream } from "./components/CameraStream";
import { SummaryCards } from "./components/SummaryCards";
import type { DashboardData } from "./types";

export const DashboardFeature: FC = () => {
  const [data, setData] = useState<DashboardData | null>(null);
  const [isLoading, setIsLoading] = useState(true);
  const [isOffline, setIsOffline] = useState(false);

  useEffect(() => {
    let cancelled = false;

    const fetchData = async () => {
      setIsLoading(true);
      setIsOffline(false);
      const result = await getDashboardData();
      if (cancelled) return;
      if (result === null) {
        setIsOffline(true);
      } else {
        setData(result);
      }
      setIsLoading(false);
    };

    void fetchData();
    return () => {
      cancelled = true;
    };
  }, []);

  if (isLoading) {
    return (
      <div className="flex items-center justify-center min-h-screen bg-slate-50">
        <div className="flex flex-col items-center gap-4 text-slate-400">
          <Loader2 size={48} className="animate-spin text-emerald-500" />
          <p className="text-sm font-medium">Memuat data dashboard…</p>
        </div>
      </div>
    );
  }

  if (isOffline || !data) {
    return (
      <div className="flex items-center justify-center min-h-screen bg-slate-50">
        <div className="flex flex-col items-center gap-4 text-slate-400">
          <ServerOff size={48} className="text-slate-300" />
          <p className="text-base font-semibold text-slate-600">Server tidak tersedia</p>
          <p className="text-sm text-slate-400">Pastikan server backend sudah berjalan.</p>
        </div>
      </div>
    );
  }

  return (
    <div className="p-6 bg-slate-50 min-h-screen space-y-6">
      <SummaryCards data={data} />
      <CameraStream />
      <ActivityTable accessLogs={data.access_logs} />
    </div>
  );
};
