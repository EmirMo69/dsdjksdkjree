# راهنمای نصب و استفاده — Backgammon Studio (Windows MVP v0.1.0)

## ۱. وضعیت فایل نصب‌کننده

اجرای عادی CI در push و Pull Request فقط تست‌ها، build فرانت‌اند، smoke مرورگر و تست‌های Rust/Windows را اجرا می‌کند؛ **به‌صورت پیش‌فرض فایل EXE یا NSIS installer تولید نمی‌کند**.

ساخت و تست نصب‌کننده فقط با اجرای دستی GitHub Actions از نوع `workflow_dispatch` و فعال کردن ورودی `build_installer=true` انجام می‌شود. بنابراین از اجرای عادی CI انتظار Artifact نصب‌کننده نداشته باشید. ساخت EXE فقط برای اعتبارسنجی انتشار و با درخواست صریح انجام شود.

## ۲. قابلیت‌های فعلی

- بازی آزاد (Free Play)، مسابقه (Match Play با گزینه‌های فعلی ۳، ۵، ۷ و ۱۱ امتیازی و چرخهٔ Crawford/Post-Crawford) و Money Game با قوانین Jacoby و Beaver.
- قوانین اصلی تخته، ورود از Bar، Bear-off، Double/Take/Pass/Beaver و ذخیرهٔ محلی بازی‌ها در SQLite.
- ورود/خروج XGID، OGID و OGXM در مسیرهای پشتیبانی‌شده.
- Tutor و Hints برای حرکت مهره‌ها، راهنمای Double/No Double و پاسخ کیوب؛ PR همچنان موقت و کالیبره‌نشده در برابر XG2 است.
- Rollout بومی با سیاست heuristic و خروجی cubeless؛ این قابلیت شبکهٔ عصبی آموزش‌دیده یا Rollout cubeful هم‌ارز XG2 نیست.

## ۳. اجرای آفلاین و دارایی‌های HedgeHog

موتور WebAssembly و مدل‌های FOX v1.0 و Aureus v0.12 از فایل‌های همراه برنامه در `public/hedgehog` بارگذاری می‌شوند. پس از نصب، برای موتور HedgeHog به CDN، حساب کاربری، API key یا دانلود مدل از اینترنت نیاز نیست. شرایط غیرتجاری و انتساب در `public/hedgehog/LICENSE.txt` درج شده است.

## ۴. اتصال اختیاری GNU Backgammon

باینری GNU Backgammon با نصب‌کنندهٔ برنامه همراه نیست. برای استفاده از مسیرهای تحلیل GNUbg:

1. GNU Backgammon را جداگانه روی Windows نصب کنید.
2. در Expert Mode، برنامه مسیر `gnubg-cli.exe` یا `gnubg.exe` را تشخیص می‌دهد؛ در صورت نیاز مسیر کامل را در تنظیمات Engine وارد کنید.
3. در Money Game، مسیرهای GNUbg برای تحلیل و Tutor در حالت‌های پشتیبانی‌شده استفاده می‌شوند. در Match Play، ارزیابی Tutor به‌صورت خودکار از HedgeHog و MWC استفاده می‌کند؛ Equity بازی پولی GNUbg جایگزین MWC نمی‌شود.

GNU Backgammon در نسخهٔ فعلی به‌صورت فرآیند خارجی اختیاری است و در نصب‌کننده بسته‌بندی نشده است.
