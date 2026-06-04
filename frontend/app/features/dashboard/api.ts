import { authFetch } from "@/lib/auth";
import type { DashboardData } from "./types";

const BASE_API_URL = import.meta.env.VITE_API_URL;

export async function getDashboardData(): Promise<DashboardData | null> {
  const response = await authFetch(`${BASE_API_URL}/dashboard/stats`);
  if (!response || !response.ok) return null;
  return response.json();
}
