import { Header } from "@/components/Header";
import { NotificationToast } from "@/components/NotificationToast";
import { Sidebar } from "@/components/Sidebar";
import { clearAuthSession, getAuthToken } from "@/lib/auth";
import {
  isAccessLogCreatedEvent,
  subscribeRealtimeEvents,
} from "@/lib/realtime";
import { ClipboardList, LayoutDashboard, Users } from "lucide-react";
import { useEffect, useMemo, useRef, useState, type FC } from "react";
import {
  Navigate,
  Outlet,
  useLocation,
  useNavigate,
  useRevalidator,
} from "react-router";

const NAV_ITEMS = [
  { label: "Dasbor", path: "/dasbor", icon: LayoutDashboard },
  { label: "Data Penghuni", path: "/data-penghuni", icon: Users },
  { label: "Log Aktivitas", path: "/log-aktivitas", icon: ClipboardList },
];

const AppLayout: FC = () => {
  const navigate = useNavigate();
  const { pathname } = useLocation();
  const revalidator = useRevalidator();
  const revalidateRef = useRef(revalidator.revalidate);
  const [isSidebarOpen, setIsSidebarOpen] = useState<boolean>(false);
  const [hasSession, setHasSession] = useState<boolean | null>(null);
  const [notification, setNotification] = useState<{
    message: string;
    type: "success" | "error";
  } | null>(null);

  useEffect(() => {
    setHasSession(Boolean(getAuthToken()));
  }, []);

  useEffect(() => {
    revalidateRef.current = revalidator.revalidate;
  }, [revalidator]);

  const activeLabel = useMemo((): string => {
    return NAV_ITEMS.find((item) => item.path === pathname)?.label ?? "Dasbor";
  }, [pathname]);

  useEffect(() => {
    if (typeof window === "undefined") return;

    const shouldWatch = pathname === "/dasbor" || pathname === "/log-aktivitas";
    if (!shouldWatch) return;

    let notifyTimeout: number | null = null;
    const unsubscribe = subscribeRealtimeEvents((payload: unknown) => {
      if (!isAccessLogCreatedEvent(payload)) return;

      const logData = payload.data as Record<string, unknown>;
      const granted = Boolean(logData.granted);
      const method = String(logData.method || "UNKNOWN");
      const message = granted
        ? `✓ Akses diterima (${method})`
        : `✗ Akses ditolak (${method})`;

      setNotification({
        message,
        type: granted ? "success" : "error",
      });

      if (notifyTimeout) window.clearTimeout(notifyTimeout);
      notifyTimeout = window.setTimeout(() => {
        setNotification(null);
      }, 3000);

      revalidateRef.current();
    });

    // Initial refresh ketika mulai subscribe.
    revalidateRef.current();

    const onOnline = () => revalidateRef.current();
    window.addEventListener("online", onOnline);

    return () => {
      window.removeEventListener("online", onOnline);
      if (notifyTimeout) window.clearTimeout(notifyTimeout);
      unsubscribe();
    };
  }, [pathname]);

  const handleLogout = () => {
    clearAuthSession();
    setHasSession(false);
    navigate("/login", { replace: true });
  };

  if (hasSession === null) {
    return null;
  }

  if (!hasSession) {
    return <Navigate to="/login" replace />;
  }

  return (
    <div className="relative flex h-screen overflow-hidden bg-[#f4f7f3] text-slate-900">
      <div className="pointer-events-none absolute inset-0 bg-[radial-gradient(circle_at_top_left,_rgba(16,185,129,0.08),_transparent_32%),radial-gradient(circle_at_bottom_right,_rgba(59,130,246,0.08),_transparent_30%)]" />
      {isSidebarOpen && (
        <div
          className="fixed inset-0 z-20 bg-black/35 backdrop-blur-[1px] lg:hidden"
          onClick={() => setIsSidebarOpen(false)}
        />
      )}

      {notification && (
        <NotificationToast
          message={notification.message}
          type={notification.type}
          onClose={() => setNotification(null)}
        />
      )}

      <Sidebar
        items={NAV_ITEMS}
        isOpen={isSidebarOpen}
        currentPath={pathname}
        onClose={() => setIsSidebarOpen(false)}
        onLogout={handleLogout}
      />

      <div className="relative z-10 flex min-w-0 flex-1 flex-col overflow-hidden">
        <Header
          title={activeLabel}
          onMenuClick={() => setIsSidebarOpen(true)}
        />
        <main className="flex-1 overflow-auto bg-[linear-gradient(180deg,#f7faf7_0%,#f4f7f3_100%)]">
          <Outlet />
        </main>
      </div>
    </div>
  );
};

export default AppLayout;
