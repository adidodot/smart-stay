const API_URL = import.meta.env.VITE_API_URL;

export function getRealtimeWebSocketUrl(): string {
  const explicitWsUrl = import.meta.env.VITE_WS_URL;
  if (explicitWsUrl) {
    return explicitWsUrl;
  }

  try {
    const url = new URL(API_URL);
    url.protocol = url.protocol === "https:" ? "wss:" : "ws:";
    url.pathname = "/ws/events";
    url.search = "";
    url.hash = "";
    return url.toString();
  } catch {
    return `${API_URL.replace(/^http/, "ws")}/ws/events`;
  }
}

export interface RealtimeAccessLogEvent {
  type: "access_log.created";
  data: Record<string, unknown>;
}

type RealtimeSubscriber = (payload: unknown) => void;

let ws: WebSocket | null = null;
let reconnectTimer: number | null = null;
let retryCount = 0;
let manualClose = false;
const subscribers = new Set<RealtimeSubscriber>();

function clearReconnectTimer() {
  if (reconnectTimer !== null && typeof window !== "undefined") {
    window.clearTimeout(reconnectTimer);
    reconnectTimer = null;
  }
}

function closeSocket() {
  if (!ws) return;
  manualClose = true;
  ws.close();
  ws = null;
}

function scheduleReconnect() {
  if (typeof window === "undefined") return;
  if (subscribers.size === 0) return;

  retryCount += 1;
  const delay = Math.min(30000, 500 * 2 ** retryCount);
  clearReconnectTimer();
  reconnectTimer = window.setTimeout(() => {
    reconnectTimer = null;
    ensureRealtimeConnection();
  }, delay) as unknown as number;
}

function ensureRealtimeConnection() {
  if (typeof window === "undefined") return;
  if (subscribers.size === 0) return;

  if (
    ws &&
    (ws.readyState === WebSocket.OPEN || ws.readyState === WebSocket.CONNECTING)
  ) {
    return;
  }

  ws = new WebSocket(getRealtimeWebSocketUrl());

  ws.addEventListener("open", () => {
    retryCount = 0;
  });

  ws.addEventListener("message", (event) => {
    try {
      const payload: unknown = JSON.parse(event.data);
      subscribers.forEach((listener) => listener(payload));
    } catch {
      // ignore malformed messages
    }
  });

  ws.addEventListener("close", () => {
    ws = null;
    if (manualClose) {
      manualClose = false;
      return;
    }
    scheduleReconnect();
  });

  ws.addEventListener("error", () => {
    // biarkan close event yang mengatur reconnect
  });
}

export function subscribeRealtimeEvents(
  listener: RealtimeSubscriber,
): () => void {
  subscribers.add(listener);
  ensureRealtimeConnection();

  return () => {
    subscribers.delete(listener);
    if (subscribers.size === 0) {
      clearReconnectTimer();
      closeSocket();
      retryCount = 0;
    }
  };
}

export function isAccessLogCreatedEvent(
  payload: unknown,
): payload is RealtimeAccessLogEvent {
  return (
    typeof payload === "object" &&
    payload !== null &&
    "type" in payload &&
    (payload as RealtimeAccessLogEvent).type === "access_log.created"
  );
}
