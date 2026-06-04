import { authFetch } from "@/lib/auth";
import { type AccessLog } from "@/types";

const BASE_API_URL: string = import.meta.env.VITE_API_URL;

export async function getAccessLogs(): Promise<AccessLog[] | null> {
  const response = await authFetch(`${BASE_API_URL}/access-logs/`);
  if (!response || !response.ok) return null;
  return response.json();
}
