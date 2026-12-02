# Transfer roster FL27 ke FootballNX secara offline

`tools/sync_fl27_transfers.py` membandingkan roster klub dari instalasi FL27
dengan database dan selector FootballNX yang dipakai saat ini. Tool membaca
`download/data_s2627.cpk` langsung. Jika save EDIT ikut diberikan, roster
yang tersimpan di EDIT dipakai untuk tim bersangkutan. Setelah tool pembaca
EDIT tersedia di PC, proses preview dan staging berjalan tanpa koneksi internet.

Tool menangani **perpindahan pemain yang sudah terdaftar di FootballNX antara
dua klub playable yang terverifikasi**. BaseId dan slot native tetap dimiliki
pemain yang sama. Nama, negara, tinggi, kaki dominan, usia, dan tipe posisi
dipakai untuk mengecek identitas. Klub dicocokkan lewat nama yang unik atau
lewat overlap pemain terverifikasi di slot yang sama.

Preview menahan pemain baru, tujuan di luar katalog, kecocokan ambigu, dan
perpindahan yang menghasilkan roster atau starting XI tidak valid. Entri
dalam laporan `held` adalah selisih untuk diperiksa. Satu pemain dapat muncul
sebagai observasi dari kedua database. Tool memakai susunan taktik FootballNX,
memperbaiki slot starter yang kosong, dan memakai nomor FL27 bila tersedia di
klub tujuan. Jika nomor itu sudah dipakai, nomor pengganti dicatat di CSV.

## 1. Preview

Jalankan dari root repo di PowerShell. Contoh memakai instalasi 27.1.0 dan
baseline update FootballNX 2.1.0 yang sudah diverifikasi.

```powershell
python tools/sync_fl27_transfers.py preview `
  --fl27-root 'D:/Games/FL27/SP Football Life 2027/SP Football Life 2027' `
  --spgame-root 'C:/Users/Administrator/Documents/SPGAME' `
  --decryptor 'local-debug/fl27-transfer-work/pes21-ml.exe' `
  --runtime-base 'dist/Prod/FootballNX27 UPDATE V2.1.0/switch/pes21_nx' `
  --selector 'local-debug/native-club-presentation-2026-10-05-v1/selector' `
  --output 'local-debug/fl27-preview-baru'
```

- Untuk roster bawaan instalasi, jalankan tanpa `--spgame-root` dan
  `--decryptor`. Untuk patch FL27 dengan beberapa CPK database, ulangi
  `--season-cpk` dalam urutan base lalu patch dengan menggantikan
  `--fl27-root`. Tabel dari patch terakhir yang menyediakannya akan dipakai.
- Untuk membaca save terenkripsi, pilih CLI `pes21-ml.exe` dari folder
  `command-line` pada rilis [PES21 ML Editor v1.1.0](https://github.com/felipemikeias/pes21-ml-editor/releases/tag/v1.1.0)
  dan arahkan `--decryptor` ke salinan lokalnya. Save dapat dipilih langsung
  dengan `--edit`, atau gunakan `--spgame-root` untuk folder standar FL27.
  Hasil dekripsi sementara dihapus sesudah dibaca. Jika sudah punya
  `data.dat` hasil dekripsi, cukup gunakan `--edit-data`.

Buka `transfers.csv` untuk perpindahan yang lolos. `held.csv` mencantumkan
observasi yang tertahan. `transfer-plan.json` menyimpan detail pencocokan klub,
hash sumber, dan hasil yang persis akan dibuat oleh tahap berikutnya.

## 2. Stage kandidat

```powershell
python tools/sync_fl27_transfers.py stage `
  --plan 'local-debug/fl27-preview-baru/transfer-plan.json' `
  --decryptor 'local-debug/fl27-transfer-work/pes21-ml.exe' `
  --output 'local-debug/fl27-candidate-baru'
```

Sertakan `--decryptor` pada stage jika preview menggunakannya. Tool memeriksa
hash sumber dan menghitung ulang seluruh rencana sebelum membuat file. Tiap
run memakai folder output baru agar kandidat bisa dibandingkan dan diulang.

Kandidat berisi `update/LooseCpk/dt200_mobile_all.cpk`, `manifest.txt`,
serta `selector/` dengan catalog dan include untuk roster, tim, dan League
scorer. Hanya tabel PlayerAssignment yang berubah di dalam CPK. Seluruh
record pemain, versi, aset, dan assignment timnas tetap sama. Save FL27 dan
runtime FootballNX yang aktif dibuka sebagai input.

Sebelum pemasangan, build NRO dengan `build-wsl.ps1` memakai konfigurasi
build target yang sudah diterima. Arahkan `-LooseManifest` ke manifest kandidat,
serta `-MigrationTeamInclude`, `-MigrationRosterInclude`, dan
`-LeagueScorerInclude` ke include di `selector/` kandidat. Pertahankan
opsi dan input lainnya dari konfigurasi build target. Gunakan
`-OutputDirectory` untuk build terpisah. Pasangkan NRO hasil build dengan
dt200 dan manifest kandidat pada baseline yang dilaporkan, lalu uji Game Plan
dan kickoff di Switch. Detail prosedur instalasi tersedia di
[panduan migrasi](PES21PLAYERMIGRATION.md#curated-team-efootballdb-transfer-updates).

Untuk update berikutnya, gunakan dt200, manifest, dan selector dari kandidat
terakhir yang sudah diterima. Simpan semuanya di folder lokal yang diabaikan
Git, termasuk preview, file EDIT, dan CPK.

Verifikasi lokal pada FL27 27.1.0 dengan save SPGAME dan baseline FootballNX
`e861c583ec78e9ae` menghasilkan 100 transfer di 92 klub. Kandidat
`5bafffc07e227085` lolos perbandingan 2.840 anggota CPK. Preview ulang terhadap
kandidat menghasilkan nol transfer tambahan untuk sumber yang sama.

## Sinkronisasi lengkap untuk offline

Gunakan `tools/sync_fl27_offline.py` bila ingin menyamakan seluruh daftar
pemain dan nomor punggung klub yang punya padanan FL27. Perintah ini mulai
dari input preview, mencari pemain yang tidak punya klub aktif, lalu
membangun ulang roster klub yang bisa diverifikasi. Pemain FL27 baru
mendapat ID lokal dan portrait netral. Slot native, BaseId, dan pemilik aset
yang sudah terverifikasi tetap mengacu pada orang yang sama.

```powershell
python tools/sync_fl27_offline.py `
  --plan 'local-debug/fl27-preview-baru/transfer-plan.json' `
  --decryptor 'local-debug/fl27-transfer-work/pes21-ml.exe' `
  --rating-library 'local-debug/fl27-transfer-work/rating-source/src' `
  --history 'local-inputs/pes21-player-migration/eF26_v551/base/tables' `
  --face-inventory 'local-inputs/pes21-player-migration/eF26_v551/face-ids.json' `
  --registry 'data/pes21_player_registry.json' `
  --output 'local-debug/fl27-offline-baru'
```

`--rating-library` menunjuk ke direktori `src` dari salinan lokal
[pes21-player-rating](https://github.com/gvoze32/pes21-player-rating/tree/17efcb174e76c496927a47c3aa5f9b388159cfbe).
Tool memeriksa layout PC terhadap field Mobile yang sudah dipakai proyek,
menyalin 25 atribut, posisi, familiarity, dan akurasi kaki lemah, lalu
mengecek hasil baca balik. OVR posisi utama dihitung dari data FL27 dan
masuk ke include rating FootballNX. Entri pemain yang diedit di save
mengambil atribut dari EDIT. Roster timnas tidak diganti.

`rosters.csv` memisahkan roster yang cocok dari klub yang masih perlu
ditinjau. `players.csv` memuat asal rating dan status identitas, dan
`identity-map.json` mencatat padanan PC/native yang dipakai. Kandidat offline
memakai pasangan database baru. Build NRO dengan include hasil tahap ini
dan regenerasi katalog Master League dari roster yang sama. Katalog
commentary juga perlu dipasangkan dengan aset yang memakai ID baru.
Manager League Online dan Master League lama tetap memakai build
sebelumnya sesuai pemeriksaan ID masing-masing.

Hasil FL27 27.1.0 untuk pasangan `5751fb78acb52b65` mencocokkan roster dan
nomor punggung 262 dari 306 klub FootballNX Mobile. Dari 44 klub yang
masih perlu review, 35 belum punya padanan di sumber FL27 dan sembilan
punya padanan. Tool menahan dua roster tujuan agar dua klub Mobile yang
belum tersinkron tetap memenuhi syarat 18 pemain pada Game Plan. Tujuh
klub lainnya masih punya pemain dengan identitas yang perlu diperiksa.
Data hasil baca balik cocok untuk 8.126 pemain, termasuk 158 pembaruan
rating saja pada klub yang belum cocok penuh, dan lima entri rating EDIT.
Kandidat menambah 831 pemain FL27 yang dinilai baru. Pemain riwayat lama
yang perlu ID baru mendapat portrait netral seperti pemain baru.

Layout roster EDIT merujuk pada [pembaca PES21 EDIT](https://github.com/FedericoTito21/pes21-editor/blob/main/pes21data.py).
Format kontainer terenkripsi ditangani oleh
[CLI pes21-ml](https://github.com/felipemikeias/pes21-ml-editor/blob/v1.1.0/docs/USAGE.md).

## Formasi bawaan FL27

Jalankan `tools/stage_fl27_formations.py` dengan instalasi `--fl27`,
`--transfer-plan` yang sudah diverifikasi, serta `--catalog` dari roster
yang akan dipakai. Berikan update kit terakhir sebagai `--baseline` dan
ulang `--fallback` untuk direktori roster dan runtime yang dirujuk manifest.
Tool menulis CPK, manifest, serta `formation-report.json` ke `--output`.

Tool mencocokkan koordinat dan peran berdasarkan strategi, fase, dan slot
XI, lalu memeriksa kembali seluruh anggota CPK. FL27 27.1.0 punya padanan
terverifikasi untuk 271 klub dan 88 timnas FootballNX. Klub tanpa padanan
tetap menggunakan data sebelumnya. Susunan pemain yang mengisi slot XI
tetap mengikuti roster FootballNX.
