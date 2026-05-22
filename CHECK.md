# CHECK.md — Smart‑Gate Testing Checklist

Panduan singkat untuk pengujian fungsionalitas firmware dan integrasi backend.

## Persiapan umum

- [✅] Pastikan `apiBaseUrl` di `firmware/main.ino` mengarah ke server yang benar
- [✅] Perangkat ESP32 diberi daya dan terhubung ke board/programmer
- [✅] Backend (FastAPI) berjalan dan endpoint kesehatan `/health` dapat diakses

## Hardware & periferal

- [✅] LCD I2C: menampilkan pesan boot (`Sistem siap` atau serupa)
  - Expected: layar menyala, teks terbaca, tidak ada karakter tersendat
- [✅] Buzzer: memicu bunyi singkat pada event test
  - Expected: bunyi terdengar saat perintah buzzer dipanggil
- [ ] Relay / motor pintu: menggerakkan kunci saat perintah buka/tutup
  - Expected: relay berubah status saat perintah `PATCH /gate/status` atau ketika akses diizinkan
- [✅] Reed switch / sensor pintu: mendeteksi status buka/tutup
  - Expected: perubahan status tercermin pada layar dan log
- [✅] RFID (MFRC522): membaca tag dan memicu alur verifikasi
  - Expected: membaca UID, menampilkan metode `B: PIN RFID` atau langsung memproses jika terdaftar
- [✅] Keypad: memasukkan PIN 4-digit dan menekan enter
  - Expected: input tanggap, PIN valid membuka kunci (jika cocok)

## Fungsi jaringan & server

- [✅] Health check: `GET /health` merespon 200 OK
  - Expected: firmware menandai `serverOnline` = true
- [✅] Fetch resident cache: `GET /residents/device/cache` (online)
  - Expected: cache tersimpan lokal (Preferences) dan digunakan saat verifikasi offline
- [✅] Face verification (online): `POST /verification/face`
  - Steps: lakukan capture wajah melalui kamera/tes; periksa respons
  - Expected: respons `granted: true` membuka kunci; `granted: false` menampilkan pesan gagal
- [✅] RFID capture (online): `POST /verification/rfid/capture` (jika tersedia)
  - Expected: server menerima payload dan mengembalikan keputusan
- [✅] Access log sync: `POST /access-logs/sync`
  - Expected: pending logs yang tersimpan dikirim dan dihapus setelah sinkron sukses

## Alur offline & pemulihan

- [✅] Verifikasi PIN / RFID saat server offline
  - Expected: sistem memeriksa `resident_cache` lokal dan mengizinkan/menolak sesuai data
- [✅] Queueing: buat akses yang belum tersinkron menjadi entry `pending_logs`
  - Expected: setelah server kembali online, `syncPendingLogsToServer()` mengirim logs
- [✅] Mode offline tidak boleh di-trigger oleh kegagalan verifikasi wajah
  - Expected: hanya health check yang mengubah `serverOnline`

## UI / UX (LCD messages)

- [✅] Pesan muat/boot: ringkas dan sesuai 2x16 (mis. `Sistem siap`)
- [✅] Saat pintu terbuka: hanya tampil `Kunci: Terbuka`
- [✅] Pesan sukses buka kunci singkat (mis. `Kunci: Terbuka`)
- [✅] Pesan gagal verifikasi menampilkan klarifikasi (mis. `Verifikasi gagal`)

## Edge cases & keamanan

- [✅] Tes kehilangan koneksi saat proses verifikasi wajah berlangsung
  - Expected: operasi gagal dengan pesan yang jelas; tidak mengubah `serverOnline`
- [ ] Tes input invalid / payload sanitization
  - Expected: server menolak input buruk; firmware tidak crash
- [ ] Periksa bahwa kredensial WiFi tidak dikomit ke VCS

## Post-deploy / operational

- [✅] Pastikan `deviceId` konsisten antar reboot (disimpan di Preferences)
- [✅] Periksa log backend untuk entri `access_logs` setelah sinkron
- [✅] Verifikasi endpoint `PATCH /gate/status` mem-reflect status fisik gate

## Acceptance criteria

- [✅] Semua item kritikal (peripheral, open/close, online verification, offline fallback, log sync) lulus
- [✅] Tidak ada kondisi yang membuat `serverOnline` berubah selain health check

Jika Anda ingin, saya bisa menambahkan langkah pengujian terperinci untuk tiap endpoint atau membuat skrip otomatis untuk simulasi akses.
