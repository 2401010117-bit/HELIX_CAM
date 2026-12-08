# HELIX CAM - Firmware ESP32-CAM (AI Thinker + OV5640)

Firmware kamera **HELIX CAM** berbasis **ESP32-CAM (AI Thinker)** dengan sensor **OV5640**. Kamera menyiarkan video **MJPEG** lewat Wi-Fi, bisa diatur dari dashboard web lewat HTTP (resolusi, kualitas, kecerahan, flash, dll.), dan memakai **WiFiManager** sehingga hotspot bisa diganti dari HP tanpa mengubah kode.

---

## Fitur

- **Live stream MJPEG** di port 81 (`/stream`).
- **Server kontrol HTTP** di port 80 (status, kontrol kamera, flash, foto, reset Wi-Fi).
- **WiFiManager**: kalau hotspot tersimpan tidak ditemukan, kamera membuat Wi-Fi `HELIX-CAM-SETUP` untuk memilih hotspot baru dari HP.
- **Auto-bitrate**: kompresi JPEG disesuaikan otomatis agar ukuran tiap frame mendekati target (KB), supaya video tetap lancar saat sinyal lemah.
- **15 pilihan resolusi** (96x96 sampai 1920x1080) yang bisa diganti langsung dari dashboard.
- **Kontrol flash** LED bawaan (GPIO 4), nyala penuh atau mati.
- **Ambil foto** satu frame lewat `/capture`.
- **CORS terbuka**, jadi dashboard yang di-host di tempat lain (mis. GitHub Pages) bisa mengakses kamera.
- **Auto-restart** bila hotspot hilang lebih dari 30 detik, lalu membuka portal Wi-Fi bila hotspot lama sudah tidak ada.
- Laporan fps, rata-rata KB/frame, dan kualitas ke Serial Monitor tiap 5 detik saat streaming.

---

## Perangkat Keras

| Komponen | Keterangan |
|---|---|
| ESP32-CAM AI Thinker | Wajib memiliki **PSRAM** |
| Kamera OV5640 | Terdeteksi dengan PID `0x5640` |
| LED flash bawaan | GPIO 4 |
| Programmer USB-Serial (FTDI/CP2102) atau board MB | Untuk upload kode |

### Pin Kamera (AI Thinker)

| Sinyal | GPIO | Sinyal | GPIO |
|---|---|---|---|
| PWDN | 32 | Y5 (D3) | 21 |
| RESET | -1 (tidak dipakai) | Y4 (D2) | 19 |
| XCLK | 0 | Y3 (D1) | 18 |
| SIOD (SDA) | 26 | Y2 (D0) | 5 |
| SIOC (SCL) | 27 | VSYNC | 25 |
| Y9 (D7) | 35 | HREF | 23 |
| Y8 (D6) | 34 | PCLK | 22 |
| Y7 (D5) | 39 | Flash LED | 4 |
| Y6 (D4) | 36 | | |

---

## Library dan Pengaturan Arduino IDE

- Board package **esp32 by Espressif**.
- Library tambahan: `WiFiManager` (tzapu). Library lain (`esp_camera`, `WebServer`, `esp_http_server`) sudah termasuk di core ESP32.

Pengaturan di menu **Tools**:

| Menu | Nilai |
|---|---|
| Board | **AI Thinker ESP32-CAM** |
| PSRAM | **Enabled** |
| Upload speed | 115200 atau 921600 |

> Jika `Camera init failed` muncul di Serial Monitor, cek: PSRAM sudah Enabled, board AI Thinker, dan kabel flat kamera terpasang dengan benar.

---

## Cara Pakai

1. Pasang kamera OV5640 ke ESP32-CAM, lalu upload kode (baud serial **115200**).
2. Setelah menyala, kamera mencoba Wi-Fi yang tersimpan selama 20 detik.
3. Jika belum ada Wi-Fi tersimpan atau gagal tersambung:
   - Sambungkan HP ke Wi-Fi **`HELIX-CAM-SETUP`** (tanpa password).
   - Halaman pengaturan terbuka (atau buka `192.168.4.1`), pilih hotspot, lalu simpan.
   - Portal aktif selama 3 menit, lalu kamera restart bila tidak ada yang dipilih.
4. Buka Serial Monitor dan catat **alamat IP kamera** yang ditampilkan.
5. Masukkan IP tersebut ke dashboard, atau tes langsung di browser:
   - Stream: `http://IP-KAMERA:81/stream`
   - Foto: `http://IP-KAMERA/capture`

---

## Endpoint HTTP

### Port 80 (server kontrol)

| Endpoint | Fungsi |
|---|---|
| `GET /` | Cek kamera online (teks biasa) |
| `GET /status` | Status kamera dalam JSON |
| `GET /control?var=<nama>&val=<nilai>` | Atur parameter kamera |
| `GET /flash?state=on` atau `off` | Nyalakan / matikan flash |
| `GET /capture` | Ambil satu foto JPEG |
| `GET /wifi-reset?ok=1` | Hapus Wi-Fi tersimpan, restart, buka portal pengaturan |

### Port 81 (stream)

| Endpoint | Fungsi |
|---|---|
| `GET /stream` | Video MJPEG (`multipart/x-mixed-replace`) |

### Respons `/status`

```json
{"ok":1,"flash":0,"ip":"192.168.1.20","q":12,"budget":25}
```

| Field | Arti |
|---|---|
| `ok` | `1` jika kamera siap |
| `flash` | `1` nyala, `0` mati |
| `ip` | IP lokal kamera |
| `q` | Nilai kualitas JPEG saat ini (makin kecil makin halus) |
| `budget` | Target ukuran frame auto-bitrate (KB), `0` = nonaktif |

### Parameter `/control`

| `var` | Nilai `val` | Keterangan |
|---|---|---|
| `flash` | `0` atau lebih dari 0 | `0` mati, selain itu menyala penuh |
| `budget` | `0` - `300` | Target KB per frame, `0` mematikan auto-bitrate |
| `framesize` | `0` - `14` | Resolusi (lihat tabel di bawah) |
| `quality` | `4` - `63` | Kualitas JPEG manual (kecil = halus) |
| `brightness` | `-2` - `2` | Kecerahan |
| `contrast` | `-2` - `2` | Kontras |
| `saturation` | `-2` - `2` | Saturasi warna |
| `vflip` | `0` / `1` | Balik vertikal |
| `hmirror` | `0` / `1` | Cermin horizontal |

Respons: `{"success":true}` bila berhasil, `{"success":false}` (HTTP 400) bila gagal.

Contoh:

```
http://IP-KAMERA/control?var=framesize&val=8
http://IP-KAMERA/control?var=budget&val=30
http://IP-KAMERA/control?var=flash&val=1
```

### Nomor Resolusi (`framesize`)

| Nomor | Resolusi | Nomor | Resolusi |
|---|---|---|---|
| 0 | 96x96 | 8 | 640x480 (VGA) |
| 1 | 160x120 (QQVGA) | 9 | 800x600 (SVGA) |
| 2 | 176x144 (QCIF) | 10 | 1024x768 (XGA) |
| 3 | 240x176 (HQVGA) | 11 | 1280x720 (HD) |
| 4 | 240x240 | 12 | 1280x1024 (SXGA) |
| 5 | 320x240 (QVGA) | 13 | 1600x1200 (UXGA) |
| 6 | 400x296 (CIF) | 14 | 1920x1080 (FHD) |
| 7 | 480x320 (HVGA) | | |

---

## Auto-Bitrate

Setiap 250 ms firmware membandingkan rata-rata ukuran frame dengan target (`budgetKB`, default **25 KB**):

- Frame terlalu besar: nilai kualitas dinaikkan (kompresi lebih kuat).
- Frame jauh di bawah target: nilai kualitas diturunkan (gambar lebih halus).
- Batas nilai kualitas otomatis: `QUALITY_MIN = 4` sampai `QUALITY_MAX = 45`.

Atur `budget=0` untuk mematikannya dan memakai kualitas manual dari `/control?var=quality`.

---

## Nilai Awal Kamera

| Parameter | Nilai awal |
|---|---|
| Resolusi | VGA (640x480) |
| Kualitas JPEG | 12 (lalu diatur otomatis) |
| Brightness / Contrast / Saturation | 1 / 0 / -2 |
| Vertical flip | Aktif |
| Horizontal mirror | Mati |
| Budget auto-bitrate | 25 KB |

Buffer frame dibuat dengan ukuran UXGA (dengan PSRAM, 2 frame buffer) agar resolusi tinggi tidak terpotong, lalu diturunkan ke VGA setelah kamera siap. Tanpa PSRAM, kamera berjalan di VGA dengan 1 frame buffer.

---

## Catatan

- Stream melayani satu klien dalam satu waktu. Jika klien putus, server siap menerima koneksi berikutnya.
- Wi-Fi dioptimalkan untuk video: mode hemat daya dimatikan dan daya pancar diatur maksimum (19,5 dBm).
- Endpoint `/wifi-reset` dan `/control` tidak memakai autentikasi. Pakai hanya di jaringan yang kamu percaya.
- Portal `HELIX-CAM-SETUP` tidak memakai password. Tambahkan password lewat `wm.autoConnect(PORTAL_NAME, "password")` bila diperlukan.

---

## Struktur Repo

```
.
├── helix_cam.ino      # Firmware ESP32-CAM
├── index.html         # Dashboard pemantau kamera (opsional)
└── README.md
```

> Sesuaikan nama file dengan isi repo kamu.

## Lisensi

Tambahkan lisensi sesuai kebutuhan (mis. MIT).
