# Marauder Web Control — ESP32 DevKit V1 (satu ESP32)

Modifikasi ESP32 Marauder v1.21.2 (target headless `GENERIC_ESP32`) yang
menambahkan Web UI kontrol lokal, supaya tidak perlu colok USB serial terus.
Tidak ada kemampuan ofensif baru: Web UI hanya menjalankan perintah CLI
Marauder yang sudah ada, dengan timer per tool.

Gunakan hanya pada perangkat/jaringan milik sendiri atau yang kamu punya izin
eksplisit untuk menguji.

## Cara kerja (satu radio Wi-Fi)

ESP32 DevKit V1 hanya punya satu radio Wi-Fi, jadi AP kontrol dan tool
Marauder tidak bisa jalan bersamaan. Alurnya:

1. **Idle** — ESP32 memancarkan Wi-Fi **`ajaib`** (password default
   `ajaib123`) dan Web UI di **http://192.168.4.1/**.
2. **Run tool radio** — setiap tool punya setting **timer dalam detik**
   (1–3600). Setelah tombol Run ditekan dan konfirmasi diterima, Wi-Fi
   `ajaib` **mati total** selama tool berjalan.
3. **Timer habis** — tool otomatis di-stop (`stopscan` + stop recon/BLE),
   Wi-Fi `ajaib` hidup lagi di `192.168.4.1`. Sambungkan ulang HP ke Wi-Fi
   itu, buka Web UI, lihat status dan daftar hasil (AP/station/BLE/SSID).
4. Timer yang dipilih dihormati: tool radio tidak dipulihkan lebih awal
   hanya karena status internalnya sesaat terlihat tidak aktif. Tombol **BOOT** di board (tahan ±1 detik saat tool jalan) adalah
   emergency stop. LED biru onboard (GPIO2) berkedip 2× cepat lalu jeda, berulang selama tool berjalan.

Perintah instan yang tidak memakai radio (`list`, `info`, `select`, `ssid`,
`settings`, `channel`, `clearlist`, dll.) dijalankan tanpa memutus AP.
Perintah custom bisa dirantai dengan titik koma (maks 4), misalnya:

```
join -a 0 -p passwordwifi; pingscan
```

Rantai seperti scan lalu select lalu attack **tidak** bekerja dalam satu
rantai, karena daftar hasil scan baru terisi setelah scan berjalan beberapa
detik. Jalankan scan dulu (timer), tunggu AP kembali, pilih target di daftar
hasil, baru jalankan tool berikutnya.

## Isi Web UI

UI putih-hijau mobile-first dengan alur utama yang jelas:

1. **Scan AP** — tombol besar scan aktif berulang sampai timer yang dipilih
   benar-benar habis (satu putaran scan aktif hanya ±2 detik). Hasil tiap
   putaran (SSID, BSSID, channel, RSSI, keamanan) digabung/dedupe per BSSID
   ke daftar AP; RSSI/channel/keamanan diperbarui dan pilihan lama
   dipertahankan. AP `ajaib` tetap mati selama durasi scan yang dipilih. Ada juga **Scan AP + station (promiscuous)** untuk
   mencoba melihat station dari trafik data.
2. **Hasil AP** — cari/filter, tap kartu besar untuk select/unselect,
   pilih semua, bersihkan pilihan, atau hapus daftar.
3. **Beacon spam SSID manual** — tulis nama dasar dan jumlah (1–50), tekan
   **Generate dari SSID manual**. Varian dibuat berurutan (mis. `Profesor`,
   `Profesor 1`, `Profesor 2`), otomatis terpilih, lalu tekan
   **Beacon spam SSID terpilih**. SSID juga bisa ditambah satu-satu,
   digenerate acak, di-tap untuk select/unselect, dipilih semua, atau
   dibersihkan pilihannya.
4. Tool Wi-Fi sniff/attack dan Bluetooth dalam kategori accordion ringkas,
   masing-masing dengan timer sendiri.
5. Hasil station/BLE/AirTag/Flipper/probe, lalu bagian **Lanjutan** untuk
   custom CLI, channel, stop, reboot, dan log kejadian.

Catatan scan: `sniffbeacon` upstream hanya mendengar/mencetak beacon dan
tidak mengisi daftar AP. Karena itu tombol utama memakai scan aktif ESP32
untuk mengisi daftar AP secara andal. Mode promiscuous `scanall` tetap ada
untuk station, tetapi station hanya muncul bila ada trafik data yang
tertangkap. Sebelum tool Marauder promiscuous/attack berjalan, hanya driver
Wi-Fi yang di-deinit agar Marauder dapat menginisialisasi driver fresh;
default event loop dan netif AP/STA dipertahankan/dipastikan ada karena
jalur attack Marauder (termasuk beacon list/random) membutuhkannya untuk
raw TX. Log kejadian Web UI mencatat status init/start dan jumlah frame
beacon yang berhasil/gagal terkirim selama timer.

Output serial penuh tidak ditangkap Web UI. Yang ditampilkan adalah status,
daftar hasil, dan log kejadian. Capture PCAP/log ke file tetap butuh SD/serial;
build biasa tanpa SD, GPS, dan layar; varian OLED menambahkan menu lokal.

## Build

Target: `GENERIC_ESP32` + `MARAUDER_WEB_CONTROL` (aktif otomatis untuk
`GENERIC_ESP32` di `esp32_marauder/configs.h`), Arduino-ESP32 core **3.3.4**,
NimBLE-Arduino **2.3.8**, dan versi library lain mengikuti
`.github/workflows/build_parallel.yml` upstream.

Board DOIT ESP32 DEVKIT V1 tidak menyediakan opsi PartitionScheme di core,
padahal Marauder butuh partisi `min_spiffs` (app 1,9 MB). Karena itu build
script memakai FQBN DOIT dengan override `build.partitions=min_spiffs` dan
`upload.maximum_size=1966080`:

```bash
./build-web-control.sh
```

Script membangun dua varian ke `build-web-control/normal/` dan
`build-web-control/oled-joystick/`. Varian OLED memakai flag tambahan
`-DMARAUDER_WEB_OLED_JOYSTICK` dan membutuhkan library Adafruit SSD1306 +
Adafruit GFX.

## Flashing

Cara paling gampang: flash **merged/factory image** di offset `0x0`
(mengandung bootloader + partition table `min_spiffs` + app):

```bash
esptool.py --chip esp32 --port COM3 --baud 921600 write_flash 0x0 marauder-web-control-devkit-v1-merged.bin
```

Ganti `COM3` dengan port board kamu (`/dev/ttyUSB0` di Linux,
`/dev/cu.usbserial-*` di macOS). Kalau upload gagal mulai, tahan tombol
**BOOT**, tekan-lepas **EN/RST**, lalu lepas BOOT dan ulangi.

Alternatif per bagian (offset ESP32 klasik):

```bash
esptool.py --chip esp32 --port COM3 --baud 921600 write_flash \
  0x1000 esp32_marauder.ino.bootloader.bin \
  0x8000 esp32_marauder.ino.partitions.bin \
  0xe000 boot_app0.bin \
  0x10000 esp32_marauder.ino.bin
```

`boot_app0.bin` ada di paket Arduino-ESP32
(`tools/partitions/boot_app0.bin`). Flash app saja di `0x10000` hanya aman
kalau partition table yang sudah terpasang memang `min_spiffs` yang sama;
kalau ragu, pakai merged image di `0x0`.

Catatan: flashing merged image menimpa firmware dan partition table lama.
Settings Marauder di SPIFFS/NVS bisa ikut ter-reset tergantung isi flash
sebelumnya.

## Pemakaian pertama

1. Nyalakan ESP32 (USB/powerbank/adaptor 5V yang cukup; radio Wi-Fi+BLE
   menarik arus puncak, power lemah bisa bikin brownout/reboot).
2. Di HP, sambungkan ke Wi-Fi **`ajaib`** dengan password default `ajaib123`. Matikan data seluler / “smart network switch” kalau HP menolak
   membuka halaman karena AP tidak ada internet.
3. Buka **http://192.168.4.1/**.
4. Tekan **Scan AP sekarang**, konfirmasi. Wi-Fi `ajaib` hilang sebentar
   selama scan aktif, lalu muncul lagi. Sambungkan ulang dan refresh —
   daftar AP terisi.
5. Tap kartu AP/SSID yang mau dipilih (hijau = terpilih), atur timer tool
   berikutnya, lalu Run.

## Limitasi dan catatan penting

- **Satu radio**: selama tool radio jalan, Web UI tidak bisa diakses sama
  sekali. Tidak ada live output dan tidak ada tombol stop dari web di tengah
  tool; gunakan timer yang masuk akal atau tombol BOOT.
- **Evil Portal**: tool ini membuat AP-nya sendiri (IP portal upstream
  `172.0.0.1`). Selama timer berjalan AP kontrol mati; setelah timer habis
  portal di-stop dan AP kontrol kembali. Build ini tanpa SD, jadi file HTML
  portal dari SD tidak tersedia; `sethtmlstr` butuh serial dan ditolak Web UI.
- **Join + ping/port scan**: `join` memakai radio sebagai station, jadi AP
  kontrol mati selama timer dan koneksi diputus saat timer habis. Gunakan
  rantai `join -a <index> -p <password>; pingscan` dalam satu timer.
- **Update firmware dari Web UI dinonaktifkan**; flash ulang lewat USB.
- **Tanpa SD/GPS**: wardrive GPS dan simpan PCAP/log ke SD tidak tersedia.
  Build biasa juga tanpa layar; varian OLED di bawah menambahkan menu lokal
  sederhana, bukan menu TFT Marauder upstream.
- AP kontrol hanya untuk kontrol lokal. Password AP adalah satu-satunya
  pengaman; siapa pun yang tahu password dan berada dalam jangkauan bisa
  menjalankan tool. Ganti password di `esp32_marauder/WebControl.cpp`
  (`kControlPassword`) lalu build ulang bila perlu.
- Kalau AP tidak muncul: cek power, tunggu ±10 detik setelah boot, dan bila
  perlu buka serial monitor 115200 baud untuk melihat log `[WebControl]`.
  Recovery selalu bisa lewat flash USB merged image di `0x0`.

## File yang diubah dari upstream

- `esp32_marauder/WebControl.h` / `WebControl.cpp` — modul Web UI baru
  (hanya ter-compile bila `MARAUDER_WEB_CONTROL` aktif).
- `esp32_marauder/WiFiScan.h` / `WiFiScan.cpp` — pastikan event loop/netif
  AP-STA ada sebelum attack init, catat return code init/start dan counter
  TX beacon, serta pertahankan netif pada build Web Control saat shutdown.
- `esp32_marauder/configs.h` — `GENERIC_ESP32` mengaktifkan
  `HAS_IDF_3`, `HAS_NIMBLE_2`, `MARAUDER_WEB_CONTROL`, dan nama hardware.
- `esp32_marauder/esp32_marauder.ino` — panggil `web_control_obj.setup()` dan
  `web_control_obj.main()` (ter-guard macro), delay loop headless 5 ms.
- `build-web-control.sh` — script build DevKit V1.
- `README-WEB-CONTROL.md` — dokumen ini.

Web UI memakai ulang `AsyncWebServer` port 80 yang sama dengan Evil Portal
upstream agar tidak bentrok bind; route `/` menyajikan halaman portal selama
mode Evil Portal aktif, dan Web UI kontrol di luar itu. Listener HTTP ditutup
sebelum tool radio berjalan dan dibuka lagi setelah AP kontrol pulih.

## Varian OLED + joystick

Firmware `marauder-web-control-oled-joystick-devkit-v1-merged.bin` adalah
Web Control yang sama, ditambah menu lokal SSD1306 dan joystick analog.
Flash tetap satu file merged trimmed di offset `0x0`. Semua hardware
tambahan ini **opsional**: LED eksternal GPIO26/27 tidak terpasang tidak
error dan tidak bootloop, hanya tidak menyala; LED biru onboard GPIO2 tetap
indikator utama. Jika OLED tidak terdeteksi, firmware tetap jalan dan Web
UI tetap bisa dipakai. SW joystick memakai input pullup sehingga switch
yang tidak terpasang terbaca lepas dan tidak menjalankan tool sendiri.
Sumbu joystick yang tidak terpasang (GPIO34/35 floating) juga dinonaktifkan
sampai kedua sumbu stabil di tengah ±1 detik, dan arah harus stabil 140 ms
sebelum bertindak, jadi menu tidak bergerak sendiri. Untuk navigasi menu
OLED, joystick tetap perlu terpasang; tanpa joystick pakai Web UI.

| Fungsi | Pin |
| --- | --- |
| OLED SSD1306 SDA | GPIO21 |
| OLED SSD1306 SCL | GPIO22 |
| OLED address | `0x3C`, 128×64 I2C |
| Joystick VRX | GPIO34 |
| Joystick VRY | GPIO35 |
| Joystick SW | GPIO32, aktif LOW / input pullup |
| LED merah eksternal | GPIO26 |
| LED biru eksternal | GPIO27 |
| LED biru onboard | GPIO2 |

Mapping joystick dipertahankan dari contoh hardware: VRX rendah = atas,
VRX tinggi = bawah, VRY rendah = kanan, VRY tinggi = kiri. Menu OLED:
**Scan AP**, **Daftar AP** (scroll, klik untuk toggle select),
**Beacon SSID terpilih**, **Sniff BLE**, **Scan AP+station**, **Info**, dan
**Reboot** (dengan konfirmasi). Klik SW = pilih/jalankan, tahan SW ±0,7
detik = kembali; saat tool berjalan tahan SW atau BOOT = emergency stop.
OLED tetap menampilkan countdown saat AP kontrol mati. LED biru onboard dan
GPIO27 berkedip 2× cepat lalu jeda selama tool kerja; LED merah GPIO26
menyala saat AP kontrol siap.
