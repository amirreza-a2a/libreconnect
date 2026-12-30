<p align="center">
<img src="resources/icons/libreconnect-128.png" width="112" height="112" alt="لوگوی LibreConnect" />
</p>

<h1 align="center">LibreConnect</h1>

<p align="center" dir="rtl">
<strong>کلاینت دسکتاپ بومی، پخش‌کنندهٔ فوری جلسات ضبط‌شده، رونویسی آفلاین فارسی/انگلیسی و ساخت بستهٔ مطالعهٔ AI، استخراج خودکار PDF اسلاید از ویدیو، حذف نویز استودیویی، ضبط زنده و دانلودر گروهی برای کلاس‌های ادوبی کانکت</strong>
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

* **پخش‌کنندهٔ فوری `.zip` (زیر ۲ ثانیه)، وب‌کم آفلاین و پرش هوشمند سکوت:** جلسات دانلودشدهٔ ادوبی کانکت را بدون تبدیل قبلی با **libmpv** پخش می‌کند؛ با پشتیبانی از اسکرین‌شیر + صدای چندترک، وایت‌برد برداری + PDF/PowerPoint، پخش همگام **وب‌کم استاد** (PiP یا صحنهٔ اصلی) و **پرش هوشمند سکوت** (`2.0x` تا `4.0x` یا پرش نرم روی سکوت‌های طولانی).

* **رونویسی آفلاین فارسی و انگلیسی با هوش مصنوعی (TinyASR):** تبدیل گفتار به متن کاملاً محلی با Silero VAD و نقطه‌گذاری، زیرنویس زنده روی ویدیو، پنل **متن کلاس** با کلیک برای پرش به لحظهٔ صحبت، **جستجوی سراسری در متن همهٔ جلسات** و **صف رونویسی دسته‌ای** در پس‌زمینه.

* **بستهٔ مطالعهٔ هوش مصنوعی و مدیریت پرامپت‌های دلخواه:** تبدیل هر جلسه به بستهٔ مطالعهٔ Markdown هماهنگ با شمارهٔ اسلاید، PDF همراه، یا پرامپت آماده با **۷ قالب داخلی قابل ویرایش** (جزوهٔ درسی، خلاصه، بانک سوال امتحانی، فرمول‌نامه، فلش‌کارت آنکی، **جزوهٔ Quarto / XeLaTeX** و **مطالعهٔ دوزبانه**)، ساخت قالب اختصاصی با متغیرهای هوشمند `{{...}}`، درون‌ریزی/برون‌ریزی JSON و ذخیرهٔ خودکار فایل برای جلسات طولانی.

* **استخراج خودکار PDF اسلاید از اسکرین‌شیر و پشتیبانی بومی PowerPoint:** تشخیص خودکار اسلایدهای یکتا از ویدیوی کلاس با انتخاب محدودهٔ کراپ (ROI)، چسباندن هوشمند اسکرول، حذف فریم‌های اضافه، بهبود خوانایی (**CrispDocument / PrintBw** با حفظ رنگ جوهر) و صفحه‌بندی هوشمند PDF — در کنار رندر بومی PowerPoint ادوبی و بازیابی خودکار PDF با **Qt PDFium**.

* **صدای استودیویی هوش مصنوعی و حذف نویز زنده:** حالت‌های **استودیو** (**DeepFilterNet3** LADSPA + اکولایزر + تنظیم بلندی `-16 LUFS`) و **شفاف** (**RNNoise** + نرمال‌سازی پویا) برای پخش شفاف در لحظه و در فایل‌های خروجی.

* **خروجی ویدیو، پادکست شب امتحان و اسلاید PDF:** خروجی کل جلسه یا بازهٔ دلخواه به **MP4 مناسب تلگرام (720p)**، **Full HD (1080p)**، **فقط صدا (M4A)**، **مرور صوتی فشردهٔ شب امتحان (`48k` مونو با حذف سکوت)** یا **PDF اسلایدها و وایت‌برد**، همراه با زیرنویس دوترکه (چت + گفتار)، پوشه‌بندی مرتب `Exports/{Media,Slides,Study}` و نمایش مستقیم فایل در فایل‌منیجر.

* **کتابخانهٔ دروس، کلاس آنلاین و دانلودر گروهی هوشمند:** دسته‌بندی پوشه‌ای با تاریخ شمسی/میلادی، نشانک، ادامهٔ خودکار و چت راست‌به‌چپ؛ ورود به کلاس با **QtWebEngine** یا **نمای نیتیو (آزمایشی)**، **ضبط زنده بدون افت کیفیت** در قالب `.zip` آفلاین و دانلود گروهی تمام جلسات از پورتال‌های دانشگاهی (سس شیراز، مودل بهشتی و سایر سرورهای ادوبی کانکت).

* **رابط کاربری دوزبانه و دسترسی‌پذیری کامل:** تغییر آنی بین **فارسی (راست‌به‌چپ)** و **انگلیسی (چپ‌به‌راست)**، سازگار با صفحه‌خوان‌های **NVDA / JAWS / Orca**، قرائت وضعیت (`Alt+S`)، جابه‌جایی سریع بین بخش‌ها (`F6` / `Shift+F6`)، تب‌ها (`Alt+1` / `Alt+2`) و ناوبری کامل با کیبورد.

## تصاویر محیط برنامه

| مدیریت پرامپت‌های مطالعهٔ هوش مصنوعی | پنجرهٔ خروجی (MP4، مرور صوتی، PDF اسلاید و زیرنویس دوترکه) |
| ----- | ----- |
| <img src="docs/screenshots/ai-prompts.png" alt="مدیریت پرامپت‌های مطالعهٔ هوش مصنوعی با ۷ قالب قابل ویرایش و متغیرهای هوشمند" /> | <img src="docs/screenshots/export-studio.png" alt="پنجرهٔ خروجی با MP4، مرور صوتی، PDF اسلایدها، صدای استودیویی DeepFilterNet3 و زیرنویس چت و گفتار" /> |
| **پخش اسکرین‌شیر، پرش هوشمند سکوت و صدای استودیویی** | **پورتال دانشگاه و دانلود گروهی جلسات** |
| <img src="docs/screenshots/player-screenshare.png" alt="پخش آفلاین اسکرین‌شیر با پرش هوشمند سکوت و صدای استودیویی" /> | <img src="docs/screenshots/batch-downloader.png" alt="دانلودر گروهی جلسات ضبط‌شده" /> |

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
