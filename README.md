# ATFS 1.1 (Amazing Technology File System)

[English](#english) | [Türkçe](#türkçe)

---

<a name="english"></a>
## English

**ATFS** is a lightweight file system written from scratch in C, featuring its own block allocator, CRC32 integrity verification, a built-in `fsck` repair tool, and an interactive command-line shell.

Developed by **Can Zone Studios**

**WARNING:** Do not test or run write/format operations directly on real physical disks or live partitions. Always use a virtual disk image **(virtual_disk.img)** or QEMU test images to avoid accidental data loss.

### Features

* **4 KB Block Architecture:** SuperBlock, block bitmap, and a fixed-size file entry table (`ATFS_FileEntry`) supporting up to 1,024 entries.
* **Data Integrity (CRC32):** Separate CRC32 checksums for both the SuperBlock and the file table, falling back to safe read-only mounting upon corruption.
* **Disk Check & Repair (`fsck`):** Detects and repairs orphan blocks, overlapping allocations, broken directory links, and size/block mismatches.
* **Interactive Shell (`atfs_shell`):** Supports familiar commands including `dir`, `cd`, `mkdir`, `rmdir`, `del`, `type`, `echo >`, `append >>`, `cp`, `ren`, `info`, `df`, and `fsck`.
* **Host Import / Export:** Transfer real files from the host OS into the virtual disk image (`virtual_disk.img`) and extract them back.
* **Freestanding Core:** `atfs.c` and `atfs.h` are written with zero `libc` dependencies, making the core engine portable to bare-metal or kernel environments.

### Build (Windows - MSVC)

From the Visual Studio Developer Command Prompt:

```cmd
cl /std:c11 /W3 /O2 /D_CRT_SECURE_NO_WARNINGS main.c atfs.c atfs_shell.c /Fe:atfs_test.exe
```

### Build (Linux / GCC)

```bash
gcc -std=c11 -O2 -Wall main.c atfs.c atfs_shell.c -o atfs_test
```

### Usage

* **Run the automated demo and persistence test:**
  ```bash
  ./atfs_test --demo
  ```
* **Format a new disk image and launch the interactive shell:**
  ```bash
  ./atfs_test --format --shell
  ```
* **Create a disk image with a custom size (e.g., 50 MB):**
  ```bash
  ./atfs_test --format --size 50 --shell
  ```
* **Import from / export to the host file system:**
  ```bash
  ./atfs_test --import host_file.txt /folder/file.txt
  ./atfs_test --export /folder/file.txt output.txt
  ```

### License

This project is dual-licensed under your choice of either the **MIT License** or **GPL-2.0-only**. See `LICENSE.txt` for full details.

---

<a name="türkçe"></a>
## Türkçe

**ATFS**, C dilinde sıfırdan geliştirilmiş; kendi blok yöneticisine, CRC32 bütünlük doğrulamasına, `fsck` disk onarım aracına ve interaktif komut satırı kabuğuna (shell) sahip hafif bir dosya sistemidir.

Geliştirici: **Can Zone Studios**

**UYARI:** Gerçek fiziksel disklerde veya aktif partition'larda doğrudan deneme yapmayın. Olası veri kaybını önlemek için yalnızca sanal disk imajı **(virtual_disk.img)** veya QEMU test imajları kullanın.

### Özellikler

* **4 KB Blok Yapısı:** SuperBlock, blok bitmap ve 1024 kayda kadar destekleyen sabit boyutlu dosya tablosu (`ATFS_FileEntry`).
* **Veri Bütünlüğü (CRC32):** SuperBlock ve dosya tablosu için ayrı CRC32 sağlama toplamı kontrolü; bozulma durumunda salt-okunur güvenli yükleme.
* **Disk Kontrol ve Onarım (`fsck`):** Yetim blokları, çakışmaları, bozuk dizin bağlantılarını ve yanlış boyut kayıtlarını tespit edip onarabilme.
* **İnteraktif Kabuk (`atfs_shell`):** `dir`, `cd`, `mkdir`, `rmdir`, `del`, `type`, `echo >`, `append >>`, `cp`, `ren`, `info`, `df`, `fsck` gibi temel dosya sistemi komutları.
* **İçe / Dışa Aktarma:** Bilgisayardaki gerçek dosyaları sanal disk imajına (`virtual_disk.img`) aktarma ve geri çıkarma.
* **Bağımsız Çekirdek:** `atfs.c` ve `atfs.h` standart C kütüphanesine (`libc`) bağımlı olmadan çalışacak şekilde tasarlanmıştır.

### Derleme (Windows - MSVC)

Visual Studio Developer Command Prompt üzerinden:

```cmd
cl /std:c11 /W3 /O2 /D_CRT_SECURE_NO_WARNINGS main.c atfs.c atfs_shell.c /Fe:atfs_test.exe
```

### Derleme (Linux / GCC)

```bash
gcc -std=c11 -O2 -Wall main.c atfs.c atfs_shell.c -o atfs_test
```

### Kullanım

* **Otomatik demo ve kalıcılık testini çalıştır:**
  ```bash
  ./atfs_test --demo
  ```
* **Yeni disk biçimlendirip kabuğu (shell) aç:**
  ```bash
  ./atfs_test --format --shell
  ```
* **Özel boyutta (örneğin 50 MB) disk oluştur:**
  ```bash
  ./atfs_test --format --size 50 --shell
  ```
* **Bilgisayardan ATFS içine dosya aktar / dışarı çıkar:**
  ```bash
  ./atfs_test --import dosya.txt /klasor/dosya.txt
  ./atfs_test --export /klasor/dosya.txt cikti.txt
  ```

### Lisans

Bu proje çift lisanslıdır (**MIT** veya **GPL-2.0-only**). Detaylar için `LICENSE.txt` dosyasına göz atabilirsiniz.
