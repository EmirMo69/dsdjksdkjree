# راهنمای نصب و استفاده — Backgammon Studio (Windows MVP v0.1.0)

## ۱. نصب برنامه روی Windows 11
1. فایل نصب‌کننده `Backgammon Studio_0.1.0_x64-setup.exe` را از بخش **Artifacts** در آخرین اجرای موفق `Backgammon Studio CI` در GitHub Actions دانلود و اجرا کنید.
2. برنامه به‌صورت پیش‌فرض بدون نیاز به اینترنت یا موتور خارجی (در حالت **آفلاین کامل**) اجرا می‌شود:
   - بازی آزاد (`Free Play`)، مسابقه (`Match Play` با جدول Crawford و MWC) و `Money Game` (Jacoby + Beaver)
   - قوانین کامل تخته، ورود از Bar، Bear-off، دوبل و نمایش Pip Count
   - ذخیره و بازیابی بازی‌ها در دیتابیس محلی SQLite و ورود/خروج `XGID`
   - شبیه‌سازی آماری `Rollout (Heuristic Sim)` با سیاست `heuristic-playout-v1` (شبیه‌سازی مونت‌کارلو، نه شبکه عصبی)

## ۲. اتصال اختیاری GNU Backgammon (برای تحلیل حرکت و Tutor فارسی)
فایل نصب‌کننده شامل باینری `GNU Backgammon` (مجوز GPLv3) **نیست**. برای فعال‌سازی تحلیل حرکت (`0-ply / 1-ply / 2-ply`) و مربی فارسی (`Tutor Mode`):
1. `GNU Backgammon` را به‌صورت جداگانه روی Windows نصب کنید (در مسیر پیش‌فرض `C:\Program Files (x86)\gnubg\` یا `C:\Program Files\gnubg\`).
2. در حالت `Expert Mode`، برنامه به‌طور خودکار `gnubg-cli.exe` / `gnubg.exe` را تشخیص می‌دهد؛ در صورت نصب در مسیر دلخواه، مسیر کامل `gnubg-cli.exe` را در کادر `Set Path` وارد و ذخیره کنید.
3. برای استفاده از مربی فارسی، تیک `Tutor Mode` را در نوار بالا فعال کنید.
