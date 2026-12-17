# Marauder Web Control — LeleXyz Edition

**ESP32 Marauder tanpa drama colok USB serial terus-menerus.**

LeleXyz Edition adalah modifikasi **ESP32 Marauder v1.21.2** untuk
**ESP32 DevKit V1** yang menambahkan Web UI kontrol lokal langsung di satu
ESP32. Saat idle, board memancarkan AP kontrol **`ajaib`**. Buka
**http://192.168.4.1/** dari HP, pilih tool, atur timer dalam detik, lalu
jalankan. Selama tool radio bekerja AP kontrol mati; begitu timer habis,
tool berhenti otomatis dan AP kembali untuk melihat hasil.

> Gunakan hanya pada perangkat dan jaringan milik sendiri, atau jaringan
> yang kamu punya izin eksplisit untuk menguji.

## Kenapa versi ini dibuat?

Marauder headless di DevKit V1 biasanya dikendalikan lewat USB serial.
Itu merepotkan kalau board sudah terpasang, memakai powerbank, atau ingin
dikendalikan cepat dari HP. LeleXyz Edition memindahkan kontrol harian ke
browser tanpa membutuhkan ESP32 kedua, bridge UART, layar, atau aplikasi
tambahan.

Tidak ada kemampuan ofensif baru yang ditambahkan. Web UI ini adalah layer
kontrol untuk perintah CLI Marauder yang sudah ada, dengan pengaman timer
agar tool tidak berjalan tanpa batas.

## Fitur modifikasi

- **Web UI putih-hijau mobile-first** langsung dari ESP32 di `192.168.4.1`, dengan alur Scan AP → tap pilih AP/SSID → jalankan tool.
- **AP kontrol `ajaib`** dengan password default `ajaib123`.
- **Timer per tool dalam detik** (1–3600 detik), termasuk custom command.
- **Auto-stop dan auto-restore AP** saat timer yang dipilih habis
  lebih awal.
- **Emergency stop fisik**: tahan tombol **BOOT** sekitar 1 detik saat tool
  berjalan.
- **LED biru GPIO2** berkedip 2× cepat lalu jeda, berulang selama tool radio aktif.
- **Scan AP aktif berulang** sampai timer habis, hasil digabung/dedupe per
  BSSID ke daftar AP (SSID/BSSID/channel/RSSI/keamanan), plus mode
  promiscuous Scan AP + station.
- **Beacon spam dari SSID manual**: generate varian berurutan dari satu nama
  dasar, otomatis terpilih, lalu langsung beacon spam SSID terpilih.
- Tool Wi-Fi scan/sniff, Wi-Fi attack, dan Bluetooth dalam accordion ringkas.
- **Varian OLED SSD1306 + joystick**: menu lokal Scan AP, daftar AP,
  beacon SSID terpilih, Sniff BLE, info, dan reboot.
- **Custom CLI command** dengan rantai maksimum 4 perintah memakai `;`.
- Daftar hasil AP, station, BLE, SSID, AirTag, Flipper, dan probe SSID.
  AP/SSID/station/BLE dipilih dengan tap kartu besar; AP/SSID punya
  pilih semua dan bersihkan pilihan.
- Tambah/generate SSID manual atau acak, set channel, stop scan, reboot,
  status perangkat, dan log kejadian dari browser.
- Perintah instan yang tidak memakai radio dapat dijalankan tanpa memutus AP.
- Firmware **merged trimmed di bawah 4 MB** siap flash sekali di offset `0x0`, tersedia versi Web biasa dan OLED + joystick.

## Kelebihan dibanding Marauder original/headless serial

| Hal | Original headless | LeleXyz Edition |
| --- | --- | --- |
| Kontrol harian | USB serial dan terminal | Browser HP lewat AP `ajaib` |
| Hardware tambahan | Kabel USB untuk kontrol | Satu ESP32 DevKit V1 saja |
| Menjalankan tool | Ketik perintah CLI | Kartu tool + timer detik |
| Menghentikan tool | Perintah serial/stop manual | Timer auto-stop atau tombol BOOT |
| Melihat hasil | Output serial | Status dan daftar hasil di Web UI |
| Memilih target | Perintah `select` manual | Tap kartu AP/SSID sampai hijau |
| Custom command | Terminal serial | Form custom command + timer |
| Flash awal | Beberapa file/offset | Merged firmware sekali di `0x0` |

Kelebihan utamanya adalah **kemudahan kontrol**, bukan kemampuan radio baru.
Batasan hardware ESP32 tetap sama.

## Cara flash

Unduh dari halaman [Releases](../../releases), lalu flash sebagai satu file
di offset **`0x0`**:

- `marauder-web-control-devkit-v1-merged.bin` — Web Control biasa.
- `marauder-web-control-oled-joystick-devkit-v1-merged.bin` — Web Control +
  OLED SSD1306 I2C (SDA GPIO21, SCL GPIO22, alamat `0x3C`) + joystick
  (VRX GPIO34, VRY GPIO35, SW GPIO32), LED merah GPIO26, LED biru GPIO27.
  LED eksternal dan OLED opsional: tidak terpasang tidak error/bootloop,
  Web UI dan LED onboard GPIO2 tetap jalan. Sumbu joystick floating tanpa
  joystick dinonaktifkan sampai stabil di tengah. Tanpa joystick, pakai Web UI
  untuk kontrol.

Contoh dengan esptool:

```bash
esptool.py --chip esp32 --port COM3 --baud 921600 write_flash 0x0 marauder-web-control-devkit-v1-merged.bin
```

Ganti `COM3` dengan port board kamu, misalnya `/dev/ttyUSB0` di Linux atau
`/dev/cu.usbserial-*` di macOS. Di aplikasi flasher Android, pilih file
merged tersebut dan isi alamat/offset **`0x0`**; slot file lain dikosongkan.

Kalau proses upload gagal mulai, tahan **BOOT**, tekan-lepas **EN/RST**,
lepas **BOOT**, lalu ulangi flashing.

> Flashing merged image menimpa firmware dan partition table lama. Settings
> Marauder di SPIFFS/NVS dapat ikut ter-reset tergantung isi flash sebelumnya.

## Cara penggunaan

1. Nyalakan ESP32 dengan sumber daya 5V yang cukup kuat.
2. Tunggu sekitar 10 detik, lalu sambungkan HP ke Wi-Fi **`ajaib`**.
3. Masukkan password default **`ajaib123`**.
4. Buka **http://192.168.4.1/**.
5. Tekan **Scan AP sekarang**, lalu konfirmasi.
6. AP `ajaib` hilang sebentar selama scan aktif. Ini normal karena ESP32
   hanya mempunyai satu radio Wi-Fi.
7. Setelah AP `ajaib` muncul lagi, sambungkan ulang HP dan refresh Web UI.
   Daftar AP akan terisi.
8. Tap kartu AP/SSID sampai hijau untuk memilihnya. Untuk beacon spam,
   generate SSID dari nama manual, pastikan SSID terpilih, lalu tekan
   **Beacon spam SSID terpilih**.

Matikan data seluler atau fitur *smart network switch* bila HP menolak
memakai AP tanpa internet.

### Custom command

Custom command memakai sintaks CLI Marauder yang sudah ada dan tetap tunduk
pada timer. Contoh rantai dalam satu timer:

```text
join -a 0 -p passwordwifi; pingscan
```

Rantai scan → select → attack tidak bekerja dalam satu kali jalan karena
daftar hasil belum terisi ketika `select` dieksekusi. Jalankan scan terlebih
dahulu, tunggu AP kembali, pilih target, baru jalankan tool berikutnya.

## Cara kerja satu radio

ESP32 DevKit V1 hanya memiliki satu radio Wi-Fi, sehingga AP kontrol dan
tool Marauder tidak dapat berjalan bersamaan:

1. **Idle:** AP `ajaib` aktif dan Web UI dapat dibuka.
2. **Tool radio dimulai:** HTTP listener ditutup dan AP kontrol dimatikan.
3. **Timer berjalan:** tidak ada live output atau tombol stop dari web.
4. **Timer habis:** tool dihentikan, AP `ajaib` dipulihkan di
   `192.168.4.1`, dan hasil dapat dilihat setelah reconnect.

Tombol **BOOT** yang ditahan sekitar 1 detik berfungsi sebagai emergency
stop fisik di tengah tool.

## Batasan

- Build biasa **headless** tanpa layar; varian OLED menambahkan menu lokal sederhana. Keduanya tanpa SD card dan GPS.
- Wardrive GPS serta penyimpanan PCAP/log ke SD tidak tersedia.
- Output serial penuh tidak ditangkap Web UI; yang ditampilkan adalah
  status, daftar hasil, dan log kejadian.
- Evil Portal membuat AP portalnya sendiri selama timer. Tanpa SD, file
  HTML portal dari SD tidak tersedia.
- Update firmware dari Web UI dinonaktifkan; flashing tetap lewat USB.
- Password AP adalah satu-satunya pengaman kontrol lokal. Default public
  `ajaib123` sebaiknya diganti sebelum pemakaian serius dengan mengubah
  `kControlPassword` di `esp32_marauder/WebControl.cpp`, lalu build ulang.
- Power yang lemah dapat menyebabkan brownout/reboot saat radio aktif.

## Status build

Revisi UI putih-hijau + OLED/joystick dan fix Scan AP/beacon ini
**compile-verified** untuk ESP32 DevKit V1, tetapi fix terbarunya **belum
hardware-tested**. Uji pertama yang disarankan: Scan AP 15 detik harus
membuat `ajaib` mati ±15 detik lalu daftar AP terisi; beacon SSID terpilih
dan beacon random harus terlihat di scan Wi-Fi HP lain selama timer, dengan
`ajaib` hilang selama tool berjalan.

## Build dari source

```bash
./build-web-control.sh
```

Build memakai target `GENERIC_ESP32` + `MARAUDER_WEB_CONTROL`, Arduino-ESP32
core 3.3.4, NimBLE-Arduino 2.3.8, dan partisi `min_spiffs`. Detail teknis,
offset flashing per bagian, dan daftar file yang diubah ada di
[`README-WEB-CONTROL.md`](README-WEB-CONTROL.md).

## Kredit dan lisensi

Proyek ini berbasis [ESP32 Marauder](https://github.com/justcallmekoko/ESP32Marauder)
v1.21.2 karya justcallmekoko dan para kontributornya. Modifikasi Web Control
LeleXyz Edition menambahkan layer kontrol lokal untuk ESP32 DevKit V1.

Lihat [`LICENSE`](LICENSE) untuk lisensi proyek. Nama, logo, dan merek
upstream adalah milik pemiliknya masing-masing; repositori ini bukan rilis
resmi upstream.
