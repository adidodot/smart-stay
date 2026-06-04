import { authFetch } from "@/lib/auth";
import { type CreateResidentRequest, type Resident } from "@/types";

const BASE_API_URL: string = import.meta.env.VITE_API_URL;

export interface RfidCaptureEvent {
  event_id: number;
  uid: string | null;
  captured_at: string | null;
}

export async function getResidents(): Promise<Resident[] | null> {
  const response = await authFetch(`${BASE_API_URL}/residents`);
  if (!response || !response.ok) return null;
  return response.json();
}

export const createResident = async (
  payload: CreateResidentRequest,
): Promise<Resident> => {
  const response = await authFetch(`${BASE_API_URL}/residents`, {
    method: "POST",
    body: JSON.stringify(payload),
  });

  if (!response || !response.ok) {
    const errorData = response ? await response.json() : {};
    throw new Error(errorData.detail || "Gagal membuat data penghuni");
  }

  return response.json();
};

export const updateResident = async (
  id: string,
  payload: CreateResidentRequest,
): Promise<Resident> => {
  const response = await authFetch(`${BASE_API_URL}/residents/${id}`, {
    method: "PATCH",
    body: JSON.stringify(payload),
  });

  if (!response || !response.ok) {
    const errorData = response ? await response.json() : {};
    throw new Error(errorData.detail || "Gagal memperbarui data penghuni");
  }

  return response.json();
};

export const deleteResident = async (id: string): Promise<void> => {
  const response = await authFetch(`${BASE_API_URL}/residents/${id}`, {
    method: "DELETE",
  });

  if (!response || !response.ok) {
    const errorData = response ? await response.json() : {};
    throw new Error(errorData.detail || "Gagal menghapus data penghuni");
  }
};

export const getResidentDetail = async (id: string): Promise<Resident> => {
  const response = await authFetch(`${BASE_API_URL}/residents/${id}`);

  if (!response || !response.ok) {
    const errorData = response ? await response.json() : {};
    throw new Error(errorData.detail || "Penghuni tidak ditemukan.");
  }

  return response.json();
};

export const getFaceEmbeddings = async (residentId: string): Promise<any[]> => {
  const response = await authFetch(
    `${BASE_API_URL}/residents/${residentId}/face-embeddings`,
  );

  if (!response || !response.ok) {
    const errorData = response ? await response.json() : {};
    throw new Error(errorData.detail || "Gagal mengambil data sampel wajah.");
  }

  return response.json();
};

export const deleteFaceEmbedding = async (
  residentId: string,
  embeddingId: string,
): Promise<void> => {
  const response = await authFetch(
    `${BASE_API_URL}/residents/${residentId}/face-embeddings/${embeddingId}`,
    {
      method: "DELETE",
    },
  );

  if (!response || !response.ok) {
    const errorData = response ? await response.json() : {};
    throw new Error(errorData.detail || "Gagal menghapus sampel wajah.");
  }
};

export const uploadFaceSamples = async (
  residentId: string,
  files: FileList,
): Promise<any> => {
  const formData = new FormData();

  Array.from(files).forEach((file) => {
    formData.append("files", file);
  });

  const response = await authFetch(
    `${BASE_API_URL}/residents/${residentId}/face-embeddings`,
    {
      method: "POST",
      body: formData,
    },
  );

  if (!response || !response.ok) {
    const errorData = response ? await response.json() : {};
    throw new Error(errorData.detail || "Gagal mengunggah sampel wajah.");
  }

  return response.json();
};

export const getLatestCapturedRfid = async (
  afterEventId: number,
): Promise<RfidCaptureEvent> => {
  const params: URLSearchParams = new URLSearchParams({
    after_event_id: String(afterEventId),
  });

  const response: Response = await fetch(
    `${BASE_API_URL}/verification/rfid/capture/latest?${params.toString()}`,
  );

  if (!response.ok) {
    throw new Error("Gagal membaca RFID dari perangkat");
  }

  return response.json();
};
