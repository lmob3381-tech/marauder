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
4. Kalau tool selesai/gagal sendiri sebelum timer habis, AP dipulihkan lebih
   awal. Tombol **BOOT** di board (tahan ±1 detik saat tool jalan) adalah
   emergency stop. LED onboard (GPIO2) menyala selama tool berjalan.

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

- Status: versi, state, scan mode, jumlah AP/station/BLE/SSID, heap, channel.
- Kartu tool Wi-Fi scan/sniff, Wi-Fi attack (target terpilih), dan Bluetooth,
  masing-masing dengan input timer sendiri.
- Perintah custom CLI + timer.
- Daftar hasil: AP, station, BLE, SSID, AirTag, Flipper, probe SSID, dengan
  checkbox pilih (select) dan tombol clear list.
- Tambah/generate SSID list, set channel (1–13, tanpa memutus AP), stop scan,
  reboot, dan log kejadian WebControl.

Output serial penuh tidak ditangkap Web UI. Yang ditampilkan adalah status,
daftar hasil, dan log kejadian. Capture PCAP/log ke file tetap butuh SD/serial;
build ini tanpa SD, GPS, dan layar.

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

Hasil ada di `build-web-control/` (`esp32_marauder.ino.bin` = app,
`esp32_marauder.ino.bootloader.bin`, `esp32_marauder.ino.partitions.bin`,
`esp32_marauder.ino.merged.bin` bila dihasilkan core).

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
4. Contoh: kartu **Scan AP + station** (`scanall`), timer 30 detik, Run,
   konfirmasi. Wi-Fi `ajaib` hilang ±30 detik. Setelah muncul lagi,
   sambungkan ulang dan refresh — daftar AP/station terisi.
5. Centang target di daftar bila tool berikutnya butuh target terpilih,
   atur timer tool itu, lalu Run.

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
- **Tanpa SD/GPS/layar**: wardrive GPS, simpan PCAP/log ke SD, dan menu layar
  tidak tersedia di build DevKit V1 ini.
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
