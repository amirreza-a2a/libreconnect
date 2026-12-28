<p align="center">
<img src="resources/icons/libreconnect-128.png" width="112" height="112" alt="لوگوی LibreConnect" />
</p>

<h1 align="center">LibreConnect</h1>

<p align="center" dir="rtl">
<strong>کلاینت دسکتاپ بومی، پخش‌کنندهٔ فوری جلسات ضبط‌شده، ضبط زندهٔ کلاس، حذف نویز هوش مصنوعی، دانلودر دسته‌جمعی و خروجی‌گیر ویدیو برای کلاس‌های ادوبی کانکت</strong>
</p>

<p align="center">
<a href="README.md">English</a> | <strong>فارسی</strong>
</p>

<p align="center">
<a href="https://github.com/amirreza-a2a/libreconnect/releases"><img src="https://img.shields.io/github/v/release/amirreza-a2a/libreconnect?style=flat-square&color=2563eb" alt="آخرین نسخه" /></a>
<a href="https://github.com/amirreza-a2a/libreconnect/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/amirreza-a2a/libreconnect/ci.yml?branch=main&style=flat-square&label=CI" alt="وضعیت CI" /></a>
<a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-22c55e?style=flat-square" alt="مجوز: GPL-3.0" /></a>
<img src="https://img.shields.io/badge/Qt-6.4%2B-41cd52?style=flat-square" alt="Qt 6" />
<img src="https://img.shields.io/badge/Platform-Windows%20%7C%20Linux-38bdf8?style=flat-square" alt="پلتفرم: ویندوز و لینوکس" />
</p>

<p align="center">
<img src="docs/screenshots/player-library.png" alt="پخش‌کنندهٔ آفلاین، کتابخانهٔ دروس و چت راست‌به‌چپ LibreConnect" width="100%" />
</p>

<div dir="rtl">

## ویژگی‌های کلیدی

* **پخش‌کنندهٔ فوری فایل‌های آفلاین `.zip` (بارگذاری در کمتر از ۲ ثانیه):** جلسات دانلودشدهٔ ادوبی کانکت را بدون نیاز به تبدیل قبلی و به‌صورت مستقیم با موتور **libmpv** پخش می‌کند؛ هم از آرشیوهای اسکرین‌شیر + صدای چندترک پشتیبانی می‌شود و هم از کلاس‌های صوتی + وایت‌برد برداری + اسلایدهای PDF، همراه با `FFmpeg`/`ffprobe` داخلی و روش پشتیبان خالص C++ برای فایل‌های FLV.

* **صدای استودیویی هوش مصنوعی و حذف نویز زنده:** حالت‌های داخلی **استودیو** (افزونهٔ **DeepFilterNet3** LADSPA + اکولایزر + تنظیم بلندی صدا روی `-16 LUFS`) و **شفاف** (**RNNoise** + نرمال‌سازی پویا) صدایی واضح هم هنگام پخش زنده و هم در فایل‌های خروجی فراهم می‌کنند.

* **کتابخانهٔ دروس و مدیریت فایل:** جلسات را در پوشه‌های درسی دسته‌بندی کنید، با جست‌وجوی آنی و مرتب‌سازی («جدیدترین»، «نام»، «دیده‌نشده‌ها») پیدایشان کنید و از تاریخ شمسی یا میلادی، نشان «دیده‌شده»، تغییر نام، انتقال، انتقال به سطل زباله، نشانک‌گذاری، ادامهٔ خودکار پخش، سرعت `0.5x` تا `3x` و چت قابل‌کلیک راست‌به‌چپ (`ftchat*.xml`) استفاده کنید.

* **وایت‌برد هم‌زمان، PDFium بومی و بازیابی خودکار PDF:** خط‌کشی‌های برداری، اشکال، اشاره‌گر لیزری و زوم/اسکرول چندفایلهٔ PDF با موتور بومی **Qt PDFium** (و جایگزین غیرهم‌زمان `pdftoppm`) نمایش داده می‌شوند. اگر PDF استاد داخل آرشیو نباشد، برنامه با نشست ذخیره‌شدهٔ شما آن را خودکار از سرور ادوبی کانکت دانشگاه دریافت می‌کند.

* **کلاس آنلاین، ضبط زنده بدون افت کیفیت و دانلود گروهی:** از طریق **QtWebEngine** داخلی یا **نمای نیتیو (آزمایشی)** مبتنی بر WebSocket/FLV وارد کلاس شوید، یک بار با سامانهٔ دانشگاه (SSO) احراز هویت کنید، لینک‌های `connectpro://` را مستقیم از مرورگر باز کنید، **کلاس آنلاین را بدون رمزگذاری مجدد** به‌صورت `.zip` آمادهٔ پخش آفلاین ضبط کنید (با قابلیت ضبط خودکار و مسیریابی پوشهٔ درس) و تمام جلسات یک درس را با **دانلودر تکی و گروهی هوشمند** ذخیره کنید.

* **خروجی ویدیو و صوت برای اشتراک‌گذاری:** هر جلسه را به **ویدیوی MP4 مناسب تلگرام (720p)**، **ویدیوی Full HD (1080p)** یا **فایل صوتی M4A** تبدیل کنید؛ همراه با پردازش اختیاری **DeepFilterNet3** و زیرنویس اختیاری چت فارسی (`mov_text` با کدگذاری UTF-8).

* **رابط کاربری دوزبانه (فارسی و انگلیسی):** پنجرهٔ انتخاب زبان در اولین اجرا و تغییر آنی بین **فارسی (راست‌به‌چپ)** و **انگلیسی (چپ‌به‌راست)** بدون نیاز به راه‌اندازی مجدد، همراه با تغییر خودکار جهت چیدمان و قالب تاریخ کتابخانه.

* **دسترسی‌پذیری برای کاربران روشن‌دل و ناوبری کامل با کیبورد:** سازگار با صفحه‌خوان‌های **NVDA / JAWS** در ویندوز و **Orca** در لینوکس، همراه با قرائت آنی وضعیت کلاس (`Alt+S`)، جابه‌جایی سریع بین بخش‌های اصلی (`F6` و `Shift+F6`)، تغییر مستقیم تب‌ها (`Alt+1` و `Alt+2`)، حلقهٔ فوکوس واضح و کنترل کامل اسلایدرها، تنظیمات، فهرست‌ها و پنجره‌ها تنها با کیبورد.

## تصاویر محیط برنامه

| خروجی اشتراک‌پذیر و صدای استودیویی DeepFilterNet3 | پورتال دانشگاه و دانلود گروهی جلسات |
| ----- | ----- |
| <img src="docs/screenshots/export-studio.png" alt="پنجرهٔ خروجی با حذف نویز استودیویی DeepFilterNet3" /> | <img src="docs/screenshots/batch-downloader.png" alt="دانلودر گروهی جلسات ضبط‌شده" /> |

## دانلود و نصب

### لینوکس: نصب خودکار با یک دستور (پیشنهادی)

این اسکریپت توزیع شما را به‌طور خودکار تشخیص می‌دهد (**اوبونتو ۲۴.۰۴ با بستهٔ `.deb`**، **آرچ/مانجارو/EndeavourOS با `.pkg.tar.zst`**، **فدورا ۴۱+ با `.rpm`** یا بستهٔ خودکفای **AppImage / Portable** برای سایر توزیع‌ها)، فایل `SHA256SUMS.txt` را بررسی می‌کند و میان‌بر منو و پشتیبانی از لینک‌های `connectpro://` را تنظیم می‌کند:

```bash
curl -fsSL https://raw.githubusercontent.com/amirreza-a2a/libreconnect/main/install.sh | bash
```

گزینه‌های اختیاری:

```bash
# نصب نسخهٔ خودکفای AppImage (بدون نیاز به sudo)
curl -fsSL https://raw.githubusercontent.com/amirreza-a2a/libreconnect/main/install.sh | bash -s -- --method appimage

# نصب نسخهٔ پرتابل بدون نیاز به FUSE و بدون نیاز به sudo
curl -fsSL https://raw.githubusercontent.com/amirreza-a2a/libreconnect/main/install.sh | bash -s -- --method portable

# حذف نصب محلی AppImage یا پرتابل
curl -fsSL https://raw.githubusercontent.com/amirreza-a2a/libreconnect/main/install.sh | bash -s -- --uninstall
```

### دانلود دستی

آخرین بستهٔ آماده برای سیستم‌عامل خود را از صفحهٔ [**Releases**](https://github.com/amirreza-a2a/libreconnect/releases) دریافت کنید:

| سیستم‌عامل | بسته | نحوهٔ نصب / اجرا |
| ----- | ----- | ----- |
| **ویندوز ۱۰ / ۱۱ (x64)** | `*-win64-setup.exe` | نصاب را اجرا کنید (شامل Qt 6، `libmpv`، `FFmpeg`/`ffprobe`؛ بدون نیاز به دسترسی ادمین) |
| **ویندوز ۱۰ / ۱۱ (پرتابل)** | `*-win64-portable.zip` | از حالت فشرده خارج کنید و `libreconnect.exe` را اجرا کنید |
| **لینوکس عمومی (AppImage)** | `*-x86_64.AppImage` | دستور `chmod +x LibreConnect-*.AppImage && ./LibreConnect-*.AppImage` را اجرا کنید |
| **لینوکس پرتابل (بدون FUSE)** | `*-linux-x86_64-portable.tar.gz` | استخراج کنید و `./run-libreconnect.sh` را اجرا کنید |
| **اوبونتو ۲۴.۰۴ (x64)** | `*-ubuntu24.04-amd64.deb` | دستور `sudo apt install ./LibreConnect-*-ubuntu24.04-amd64.deb` را اجرا کنید |
| **فدورا ۴۱ (x64)** | `*-fedora41-x86_64.rpm` | دستور `sudo dnf install ./LibreConnect-*-fedora41-x86_64.rpm` *(نیازمند RPM Fusion Free برای `mpv-libs`/`ffmpeg`)* |
| **آرچ / مانجارو / EndeavourOS** | `*-arch-x86_64.pkg.tar.zst` | دستور `sudo pacman -U ./LibreConnect-*-arch-x86_64.pkg.tar.zst` را اجرا کنید |

## ساخت از سورس

### اوبونتو ۲۴.۰۴

```bash
sudo apt install build-essential cmake ninja-build pkg-config \
  qt6-base-dev qt6-declarative-dev qt6-tools-dev qt6-webengine-dev qt6-pdf-dev qt6-websockets-dev \
  libmpv-dev ffmpeg poppler-utils

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
./build/libreconnect
```

همچنین می‌توانید فایل ضبط‌شدهٔ `.zip` یا لینک `connectpro://` را مستقیم از ترمینال باز کنید:

```bash
./build/libreconnect ~/Downloads/lecture.zip
```

### فدورا ۴۱

```bash
sudo dnf install cmake ninja-build pkgconf-pkg-config gcc-c++ \
  qt6-qtbase-devel qt6-qtdeclarative-devel qt6-qttools-devel qt6-linguist qt6-qtwebengine-devel \
  qt6-qtwebsockets-devel mpv-libs-devel mesa-libGL-devel ffmpeg poppler-utils

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

### آرچ لینوکس

```bash
sudo pacman -S --needed base-devel cmake ninja pkgconf \
  qt6-base qt6-declarative qt6-tools qt6-webengine qt6-websockets mpv ffmpeg

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

### تست‌ها و بسته‌بندی محلی

```bash
# اجرای تست‌های واحد
ctest --test-dir build --output-on-failure

# ساخت محلی بستهٔ .deb (اوبونتو) یا .rpm (فدورا)
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build -j"$(nproc)"
(cd build && cpack -G DEB) # یا: cpack -G RPM
```

## مستندات

* [**راهنمای رفع اشکال (فارسی)**](docs/TROUBLESHOOTING.fa.md) ([English](docs/TROUBLESHOOTING.md)): راه‌حل مشکلات زیرنویس، ورود و فیلترشکن دانشگاه، پیدا نشدن PDF، گرافیک Wayland/Qt در لینوکس، FFmpeg و جمع‌آوری لاگ پاک‌سازی‌شده.
* [**معماری پروژه (انگلیسی)**](docs/ARCHITECTURE.md): نقشهٔ ماژول‌ها، نمودار جریان داده و قوانین مهندسی اصلی.
* [**راهنمای مشارکت (انگلیسی)**](CONTRIBUTING.md): پیش‌نیازهای ساخت در لینوکس و ویندوز، آزمون‌های اجباری و چک‌لیست PR.
* [**تغییرات نسخه‌ها**](CHANGELOG.md): تاریخچهٔ انتشارها و تغییرات منتشرنشده.

## مجوز

تحت مجوز [GNU General Public License v3.0](LICENSE) منتشر می‌شود.

</div>
