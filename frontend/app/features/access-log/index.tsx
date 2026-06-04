import { exportLogsToCSV } from "@/lib/utils";
import { type AccessLog } from "@/types";
import { Download, Loader2, ServerOff } from "lucide-react";
import { type FC, useEffect, useState } from "react";
import { getAccessLogs } from "./api";
import { LogFilter } from "./components/LogFilter";
import { LogPagination } from "./components/LogPagination";
import { LogTable } from "./components/LogTable";

export const AccessLogFeature: FC = () => {
  const [initialLogs, setInitialLogs] = useState<AccessLog[]>([]);
  const [isLoading, setIsLoading] = useState(true);
  const [isOffline, setIsOffline] = useState(false);

  const [searchQuery, setSearchQuery] = useState("");
  const [statusFilter, setStatusFilter] = useState("All");
  const [dateFilter, setDateFilter] = useState("");
  const [currentPage, setCurrentPage] = useState<number>(1);
  const itemsPerPage: number = 10;

  useEffect(() => {
    let cancelled = false;

    const fetchData = async () => {
      setIsLoading(true);
      setIsOffline(false);
      try {
        const result = await getAccessLogs();
        if (cancelled) return;
        if (result === null) {
          setIsOffline(true);
        } else {
          setInitialLogs(result);
        }
      } catch (e) {
        if (!cancelled) setIsOffline(true);
      } finally {
        if (!cancelled) setIsLoading(false);
      }
    };

    void fetchData();
    return () => {
      cancelled = true;
    };
  }, []);

  const filteredLogs = initialLogs.filter((log: AccessLog) => {
    if (!log) return false;

    const name: string = log.resident?.name ?? "Orang Tidak Dikenal";
    const statusLabel: string = log.granted ? "VALID" : "GAGAL";
    const logDate: string = new Date(log.created_at)
      .toISOString()
      .split("T")[0];

    const matchesSearch: boolean = name
      .toLowerCase()
      .includes(searchQuery.toLowerCase());

    const matchesStatus: boolean =
      statusFilter === "All" || statusLabel === statusFilter;

    const matchesDate: boolean = dateFilter === "" || logDate === dateFilter;

    return matchesSearch && matchesStatus && matchesDate;
  });

  const totalPages: number = Math.ceil(filteredLogs.length / itemsPerPage);

  const paginatedLogs: AccessLog[] = filteredLogs.slice(
    (currentPage - 1) * itemsPerPage,
    currentPage * itemsPerPage,
  );

  useEffect(() => {
    setCurrentPage(1);
  }, [searchQuery, statusFilter, dateFilter]);

  if (isLoading) {
    return (
      <div className="flex items-center justify-center min-h-screen bg-slate-50">
        <div className="flex flex-col items-center gap-4 text-slate-400">
          <Loader2 size={48} className="animate-spin text-emerald-500" />
          <p className="text-sm font-medium">Memuat data log aktivitas…</p>
        </div>
      </div>
    );
  }

  if (isOffline) {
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
      <div className="flex justify-end">
        <button
          onClick={() => exportLogsToCSV(filteredLogs)}
          className="flex items-center gap-2 bg-[#10b981] hover:bg-[#059669] text-white px-4 py-2 rounded-md font-medium transition-colors shadow-sm"
        >
          <Download size={18} />
          Export ke CSV
        </button>
      </div>

      <div className="bg-white rounded-xl shadow-sm border border-slate-100 p-6 space-y-6">
        <LogFilter
          searchQuery={searchQuery}
          setSearchQuery={setSearchQuery}
          statusFilter={statusFilter}
          setStatusFilter={setStatusFilter}
          dateFilter={dateFilter}
          setDateFilter={setDateFilter}
        />

        <LogTable logs={paginatedLogs} />

        <LogPagination
          currentPage={currentPage}
          totalPages={totalPages}
          totalItems={filteredLogs.length}
          itemsPerPage={itemsPerPage}
          onPageChange={setCurrentPage}
        />
      </div>
    </div>
  );
};
