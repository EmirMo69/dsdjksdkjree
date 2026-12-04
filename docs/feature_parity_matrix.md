# Feature Parity Matrix (ماتریس تفکیک‌شده تطبیق امکانات)

> **وضعیت سند:** این ماتریس در ابتدا به‌عنوان نقشهٔ راه پیش از پیاده‌سازی نوشته شده است. وضعیت‌های `Not Started` در جدول‌ها، وضعیت تاریخیِ زمان تدوین سند هستند و نباید به‌عنوان گزارش زندهٔ کد فعلی تفسیر شوند. تا زمانی که هر قابلیت با کد، تست و شواهد اجرایی تطبیق داده نشده، وضعیت آن «ممیزی‌نشده» محسوب می‌شود.
>
> **آخرین بازبینی:** 2026-12-04 — وضعیت‌های زیر فقط به تغییرات تأییدشدهٔ PR شمارهٔ 10 و CI مرتبط با آن اضافه شده‌اند؛ این بازبینی ممیزی کامل تمام قابلیت‌های پروژه نیست.
>
> ### وضعیت تأییدشده در PR شمارهٔ 3
>
> موارد زیر در تغییرات شاخهٔ `feat/post-move-tutor-evaluation` پیاده‌سازی شده‌اند؛ تأیید نهایی آن‌ها منوط به سبز شدن مراحل مرتبط CI و بررسی عملکرد است:
>
> - ارزیابی پس از حرکت کامل بازیکن انسانی با استفاده از snapshot پیش از حرکت و تاس اصلی؛
> - مقایسهٔ حرکت انجام‌شده با خروجی رتبه‌بندی‌شدهٔ موتور و جلوگیری از تولید نمره با مقادیر heuristic؛
> - اتصال آفلاین HedgeHog WASM و مدل همراه برنامه، به‌همراه تست smoke واقعی در Chromium؛
> - انتخاب و مرتب‌سازی حرکت‌های برتر بر اساس Equity در بازی پولی یا MWC در مسابقه؛ این رتبه‌بندی MWC به‌معنای فعال بودن نمره‌دهی Tutor در Match Play نیست.
> - نمایش نتیجهٔ Tutor، افت Equity، حرکت انجام‌شده و بهترین حرکت، همراه با توضیح فارسی؛
> - Hint پیش از حرکت به‌عنوان عملی جدا از ارزیابی پس از حرکت.
>
> **محدودیت تأییدشده:** در Match Play، Tutor اختلاف شانس برد مسابقه (MWC) را گزارش می‌کند؛ این اختلاف با آستانه‌های خطای Equity بازی پولی به Inaccuracy/Mistake/Blunder تبدیل نمی‌شود و با برچسب «ارزیابی مسابقه» نمایش داده می‌شود. نامزدهای فاقد MWC معتبر رد می‌شوند و هیچ fallback به Equity انجام نمی‌شود.
>
> **مرز موتورهای Tutor:** در HedgeHog، Match Play با MWC مستقیم موتور ارزیابی می‌شود. مسیر فعلی GNUbg فقط Equity را از خروجی `hint` استخراج می‌کند؛ بنابراین Match Play را در این مسیر رد می‌کند تا Equity بازی پولی به‌اشتباه به‌عنوان MWC یا خطای مسابقه تفسیر نشود. برای Match Play باید موتور HedgeHog انتخاب شود. در Free Play و Money Game، GNUbg می‌تواند ارزیابی Equity ارائه کند.
>
> **اعتبارسنجی نامزدها:** اگر حتی یکی از خروجی‌های موتور در لیست Tutor امتیاز نامعتبر، OGID خراب، تاس باقی‌مانده یا صفحه‌ای خارج از حرکات قانونی داشته باشد، کل نمره‌دهی رد می‌شود؛ حذف خاموش ردیف خراب ممنوع است، چون می‌تواند بهترین حرکت را از فهرست حذف کند.
>
> **شواهد CI قبلی:** اجرای شمارهٔ `47066836071` روی commit `da2f43f`: بررسی TypeScript، تست‌های Vitest، build فرانت‌اند، smoke test موتور HedgeHog در Chromium، تست‌های Rust، ساخت و نصب/اجرای/حذف آزمایشی نصب‌کنندهٔ ویندوز و تست‌های یکپارچه‌سازی GNU Backgammon همگی موفق شدند.
>
> **قاعدهٔ نگهداری:** وضعیت هر ردیف این ماتریس فقط پس از بررسی کد مربوط، تست پذیرش و نتیجهٔ اجرایی به‌روزرسانی شود. از تبدیل خودکار همهٔ ردیف‌ها به «تکمیل‌شده» یا «در حال توسعه» بدون شواهد خودداری شود.

### وضعیت تأییدشده در توسعهٔ گزارش Cube در PR شمارهٔ 10

- هر رکورد جدید حرکت یا تصمیم، snapshot پیش از اقدام را نگه می‌دارد: صفحه، مقدار و مالکیت مکعب، امتیاز مسابقه، طول مسابقه، Crawford، Jacoby و Beaver.
- انتخاب «No double» پیش از پرتاب تاس، فقط زمانی ثبت می‌شود که مکعب واقعاً برای بازیکن قابل دوبرابر کردن باشد.
- تحلیل گزارش با فرمان Cube Hint خود GNU Backgammon انجام می‌شود و سه Equity اصلی «No double»، «Double/Pass» و «Double/Take» را از خروجی موتور استخراج می‌کند.
- تصمیم‌های Take/Pass از دید بازیکن پاسخ‌دهنده مقایسه می‌شوند؛ تصمیم‌های Double/No double از دید بازیکن پیشنهاددهنده. در Match Play، وضعیت و امتیاز تاریخی از XGID به GNUbg داده می‌شود تا ارزیابی cubeful وابسته به امتیاز مسابقه باشد.
- رکوردهای قدیمی که context تاریخی مکعب/مسابقه را ندارند، برای تحلیل Cube به‌صورت حدسی نمره نمی‌گیرند.
- در گزارش Checker، تعداد fallbackهای cubeless جداگانه در یادداشت گزارش اعلام می‌شود تا مشخص باشد کدام تصمیم‌ها اثر مکعب دوبرابرکننده را در امتیاز خود ندارند.
- دکمهٔ تسلیم از میان‌بر `R` نیز باز می‌شود و از نوار جداگانهٔ اقدامات تخته قابل دسترسی است؛ هنگام تغییر فاز یا ورود به Replay، منوی تسلیم بسته می‌شود. در حالت Hints، حرکت ابتدا ثبت می‌شود و هشدار پس از آماده‌شدن تحلیل نمایش داده می‌شود؛ تحلیل نباید ثبت حرکت را معطل کند.
- در Replay، امتیاز و طول مسابقه از context تاریخی همان رکورد خوانده می‌شود، نه از امتیاز فعلی مسابقه؛ برای ذخیره‌های قدیمی فاقد context، fallback به وضعیت فعلی باقی می‌ماند.
- جست‌وجوی HedgeHog دیگر بلافاصله پس از پرتاب تاس اجرا نمی‌شود. در Tutor، موتور پس از ارسال حرکت کامل فعال می‌شود و تأیید حرکت تا پایان ارزیابی معتبر منتظر می‌ماند؛ در Hints، حرکت ابتدا ثبت و انیمیشن آن اجرا می‌شود و سپس تحلیل پس‌زمینه آغاز می‌شود. در نتیجه موتور هنگام جابه‌جایی مهره‌ها یا انیمیشن ثبت حرکت برای CPU با رابط کاربری رقابت نمی‌کند.
- Beaver اکنون یک فاز مستقل `BeaverOffered` دارد: پس از redouble، پیشنهاددهندهٔ دوبل اولیه باید Take یا Drop را انتخاب کند. Drop امتیاز دوبل اولیه (نصف مقدار مکعب پس از Beaver) را واگذار می‌کند؛ Take مکعب چهاربرابری را حفظ می‌کند و نوبت به بازیکن اصلیِ پیشنهاددهندهٔ دوبل برمی‌گردد.
- پاسخ Beaver برای حداکثر مکعب ۶۴ محدود شده است؛ بنابراین Beaver فقط وقتی مقدار مکعب پیش از دوبل حداکثر ۱۶ باشد فعال می‌شود. وضعیت در انتظار Beaver نیز در autosave ذخیره و قابل بازیابی است؛ خروجی OGXM هم context تاریخی مکعب را نگه می‌دارد. OGID برای Beaver کد مستقل ندارد و آن را فقط به‌صورت یک cube offer عمومی صادر می‌کند؛ OGXM علاوه بر OGID، فاز جاری و اطلاعات پیشنهاد تسلیم را جداگانه ذخیره می‌کند تا بازیابی دقیق وضعیت‌های Beaver و Resignation ممکن باشد.
- رایانه پیش از رول در صورت امکان دوبل، پیشنهاد Cube Hint خود GNUbg را بررسی می‌کند و فقط وقتی اقدام پیشنهادی صریحاً Double باشد مکعب را پیشنهاد می‌دهد. اگر Beaver در آن موقعیت مجاز باشد، به‌دلیل نبود مدل مستقل Beaver در Hint استاندارد، رایانه محافظه‌کارانه دوبل نمی‌کند.
- پاسخ خودکار رایانه به Double و Beaver هنوز ارزیابی واقعی Equity نیست و از fallback سادهٔ Pip Count استفاده می‌کند؛ اختلاف Pip از دید بازیکن پاسخ‌دهنده محاسبه می‌شود تا رفتار برای سفید و سیاه متقارن باشد. این قاعدهٔ ۲۸ پیپی صرفاً heuristic است و جایگزین تحلیل GNUbg/HedgeHog نیست.

**محدودیت‌های فعلی:** ارزیابی عددی مستقل Beaver هنوز در گزارش Cube پشتیبانی نمی‌شود؛ تصمیم‌های Beaver و موقعیت‌هایی که امکان قانونی Beaver دارند از امتیازدهی استاندارد Cube کنار گذاشته می‌شوند و این حذف در یادداشت گزارش اعلام می‌شود. گزارش PR همچنان موقت است و کالیبراسیون نهایی با XG2 انجام نشده است. اجرای واقعی CLI برای Cube Hint در CI ویندوز بررسی می‌شود.

---

## بخش A: حالت‌های بازی (Game Modes)

| شناسه | نام قابلیت | مرجع | وضعیت | وابستگی فنی | تست پذیرش (Acceptance Test) | محدودیت احتمالی | سطح اطمینان |
|---|---|---|---|---|---|---|---|
| A1 | Free Play (بازی آزاد با کامپیوتر) | HH / XG2 | Not Started | Core Rules, Engine Adapter, Board UI | انجام یک دست کامل تا اتمام و ثبت امتیاز | — | بالا |
| A2 | Match Play (مسابقه امتیازی تا ۹۹ امتیاز) | HH / XG2 | Not Started | Match State, Crawford Rule, MET | اجرای کامل مسابقه ۳ و ۷ امتیازی با بررسی امتیاز نهایی | — | بالا |
| A3 | Tutor Mode (هشدار پیش از ثبت خطای بزرگ) | HH / XG2 | Not Started | Real-time Eval, Error Thresholds | انجام عمدی یک Blunder و تأیید توقف/هشدار پیش از قفل شدن حرکت | — | بالا |
| A4 | Teaching Mode (نمایش تحلیل و آموزش حین بازی) | XG2 / HH | Not Started | Hint Engine, Tactical Explainer | نمایش هم‌زمان بهترین حرکات، Equity و توضیح فارسی حین نوبت | نیاز به تکمیل قواعد توضیح فارسی | بالا |
| A5 | Coaching Mode (راهنمایی محدود بدون نمایش اعداد کامل) | XG2 | Not Started | Filtered Hint UI | تأیید مخفی بودن اعداد خام Equity/MWC هنگام نمایش راهنما | — | بالا |
| A6 | Competition Mode (تحلیل پس‌زمینه بدون توقف بازی) | XG2 | Not Started | Background Worker Queue | بازی بدون تأخیر و مشاهده نتایج تحلیل پس از پایان دست | وابسته به منابع CPU | بالا |
| A7 | Ironman Mode (ثبت خودکار و غیرقابل حذف در پروفایل) | XG2 | Not Started | Profile DB (Locked Records) | تلاش برای حذف/ویرایش رکورد Ironman و تأیید مسدود بودن آن | — | بالا |
| A8 | Money Game (امتیازدهی مالی بدون پول واقعی + Jacoby/Beaver) | XG2 / HH | Not Started | Money Rules, Auto-Double | تست دقیق Jacoby، Beaver و محاسبه امتیاز پایان جلسه | — | بالا |
| A9 | Play from Position (شروع بازی از موقعیت دلخواه) | XG2 / HH | Not Started | Position Setup, XGID | بارگذاری یک XGID دلخواه و بازی با موتور از همان نقطه | — | بالا |
| A10 | Auto Play (بازی خودکار هر دو طرف توسط موتور) | XG2 | Not Started | Engine-vs-Engine Loop | اجرای خودکار یک مسابقه ۵ امتیازی بین دو سطح موتور | — | بالا |

---

## بخش B: موتور تحلیل حرفه‌ای (Analysis Engine & Batch)

| شناسه | نام قابلیت | مرجع | وضعیت | وابستگی فنی | تست پذیرش (Acceptance Test) | محدودیت احتمالی | سطح اطمینان |
|---|---|---|---|---|---|---|---|
| B1 | ارزیابی `1-ply` (۰ نگاه به جلو) | XG2 / HH | Not Started | Native NN Evaluator | زمان پاسخ زیر ۱ میلی‌ثانیه و تطابق خروجی بردار ۵تایی | دقت پایین‌تر در کنتاکت پیچیده | بالا |
| B2 | ارزیابی `2-ply` (۱ رول نگاه به جلو) | XG2 / HH | Not Started | 21-Roll Expectiminimax | مقایسه زمان و توافق حرکت با مرجع | — | بالا |
| B3 | ارزیابی `3-ply` (۲ رول نگاه به جلو) | XG2 / HH | Not Started | Pruning + Expectiminimax | تحلیل یک مسابقه کامل در زمان قابل قبول | — | بالا |
| B4 | ارزیابی `4-ply` (۳ رول نگاه به جلو) | XG2 | Not Started | AVX2 / Multi-thread + Move Filter | بنچمارک روی ۵۰ موقعیت کنتاکت بدون افت حافظه | زمان‌بر روی CPU ضعیف | متوسط-بالا |
| B5 | ارزیابی `5-ply+` (۴+ رول نگاه به جلو) | XG2 | Not Started | Beam Pruning + 2GB Cache | تکمیل تحلیل یک موقعیت بدون خطای Out-of-Memory | نیازمند سخت‌افزار قوی | متوسط |
| B6 | تحلیل با Rollout و Deep Rollout | XG2 | Not Started | Rollout Engine | مقایسه پایداری Equity در پایان Rollout | — | بالا |
| B7 | تنظیمات مجزا برای Initial Analysis و Re-analysis | XG2 | Not Started | Analysis Config Store | اجرای تحلیل اولیه ۲-ply و سپس Re-analysis با ۴-ply | — | بالا |
| B8 | سیستم تحلیل دومرحله‌ای (Two-pass Analysis) | XG2 | Not Started | Pass 1 & Pass 2 Scheduler | ارسال خودکار خطاهای Pass 1 به Pass 2 با عمق بیشتر | — | بالا |
| B9 | آستانه‌های قابل تنظیم (Different, Error, Blunder, Outplay, Luck) | XG2 | Not Started | Threshold Classifier | تغییر آستانه Blunder و بررسی تغییر برچسب حرکات | — | بالا |
| B10 | تنظیمات مجزا برای Checker Play و Cube Decisions | XG2 | Not Started | Separate Eval Config | تحلیل هم‌زمان Checker با 3-ply و Cube با 4-ply | — | بالا |
| B11 | **Batch Analyze** (تحلیل دسته‌ای چندین فایل مسابقه) | XG2 | Not Started | Multi-file Queue Worker | افزودن ۵ فایل مسابقه به صف و ذخیره خودکار همه تحلیل‌ها | مصرف بالای CPU در صف طولانی | بالا |
| B12 | **Resignation Analysis** (تحلیل صحت تسلیم شدن) | XG2 | Not Started | Gammon/BG Eval + MET | بررسی رد یا پذیرش تسلیم (Normal/Gammon/BG) بر اساس Equity | — | بالا |

---

## بخش C: سیستم Rollout حرفه‌ای

| شناسه | نام قابلیت | مرجع | وضعیت | وابستگی فنی | تست پذیرش (Acceptance Test) | محدودیت احتمالی | سطح اطمینان |
|---|---|---|---|---|---|---|---|
| C1 | پروفایل **Native-Fast** (الهام‌گرفته از XG Roller) | XG2 (مستقل) | Not Started | 42 Trials, 5-move Truncation | اجرا در زیر ۱ ثانیه روی ۴۲ بازی متوازن | دقت پایین‌تر از پروفایل‌های عمیق | بالا |
| C2 | پروفایل **Native-Standard** (الهام‌گرفته از XG Roller+) | XG2 (مستقل) | Not Started | 180–360 Trials, CI Stop | توقف خودکار در صورت رسیدن CI Half-Width به ≤ ۰.۰۱۰ | نیازمند بنچمارک تطبیقی | متوسط-بالا |
| C3 | پروفایل **Native-Deep** (الهام‌گرفته از XG Roller++) | XG2 (مستقل) | Not Started | 3-ply Truncation + Cube | تکمیل Rollout روی موقعیت پیچیده با ۳-ply | زمان اجرا ۱۵ تا ۶۰ ثانیه | متوسط-بالا |
| C4 | Rollout سفارشی (Custom Rollout) | XG2 | Not Started | Custom Params UI | تنظیم دستی تعداد Trials، عمق Truncation و شرط توقف | — | بالا |
| C5 | **Batch Rollout** (صف‌بندی چند موقعیت/مسابقه) | XG2 | Not Started | Persistent Job Queue | نشانه‌گذاری ۵ موقعیت و اجرای متوالی تمام صف | — | بالا |
| C6 | Rollout هم‌زمان چندین حرکت کاندیدا | XG2 | Not Started | Parallel Candidate Runner | اجرای هم‌زمان ۳ حرکت و رتبه‌بندی زنده آن‌ها | — | بالا |
| C7 | توقف (Pause)، ادامه (Resume) و ذخیره خودکار (Auto-Save) | XG2 | Not Started | SQLite Checkpoint (every 5s) | بستن اجباری برنامه در میانه Rollout و ادامه دقیق از همان Trial | — | بالا |
| C8 | نمایش تعداد بازی، Confidence Interval (Half/Full) و شاخص اطمینان | XG2 | Not Started | Statistical Aggregator | صحت فرمول `1.96 * s / sqrt(n)` روی داده‌های نمونه | — | بالا |
| C9 | تنظیم مستقل **Variance Reduction** و **Stratified Sampling** | XG2 | Not Started | Control Variates + Balanced RNG | اثبات کاهش واریانس با VR روشن در مقایسه با VR خاموش | پیاده‌سازی دقیق VR حساس است | متوسط-بالا |
| C10 | مقایسه زنده نتایج Rollout با ارزیابی شبکه عصبی (NN Eval) | XG2 | Not Started | Comparison Panel | نمایش هم‌زمان اختلاف Equity بین NN و Rollout | — | بالا |

---

## بخش D، E، F: پایگاه‌های داده و جداول مرجع

| شناسه | نام قابلیت | مرجع | وضعیت | وابستگی فنی | تست پذیرش (Acceptance Test) | محدودیت احتمالی | سطح اطمینان |
|---|---|---|---|---|---|---|---|
| D1 | ذخیره و نمایش حرکات شروع استاندارد و پاسخ‌ها (Opening Book) | XG2 | Not Started | OBDB / SQLite Store | بازیابی فوری تمام ۲۱ تاس اول و پاسخ‌های استاندارد | — | بالا |
| D2 | پشتیبانی از Match Scoreها و Unlimited در Opening Book | XG2 | Not Started | Score-indexed Lookup | تفاوت پیشنهاد کتاب در امتیاز `0-0` در برابر `DMP` | — | بالا |
| D3 | نمایش پیشنهاد Opening Book در پنل Hint + امکان غیرفعال‌سازی | XG2 | Not Started | Hint Panel Hook | قطع و وصل گزینه در تنظیمات و تغییر فوری خروجی پنل | — | بالا |
| D4 | به‌روزرسانی پایگاه داده + **ثبت و نمایش نام سازنده Rollout** | XG2 | Not Started | Attribution Schema | نمایش اجباری نام نویسنده Rollout در هر رکورد واردشده | — | بالا |
| E1 | **Bear-off DB**: محاسبه دقیق برد/گمن، **EPC** و شانس Race | XG2 | Not Started | Exact DP Engine | تطابق ۱۰۰٪ مقادیر EPC با مقادیر ریاضی مرجع | — | بالا |
| E2 | اتصال Bear-off DB به موتور تحلیل به‌جای شبکه عصبی | XG2 | Not Started | Engine Adapter Hook | تأیید استفاده از Exact Lookup در موقعیت‌های ۶ مهره | — | بالا |
| E3 | تولید Bear-off DB در تنظیمات با انتخاب اندازه متناسب با RAM | XG2 | Not Started | DB Generator, RAM Profiler | تولید موفق دیتابیس ۶ مهره و اعمال محدودیت حافظه | دیتابیس ۱۳ نقطه نیازمند چند GB فضا | بالا |
| F1 | محاسبه **MWC** بر اساس امتیاز فعلی و پشتیبانی از **Crawford Rule** | XG2 / HH | Not Started | MET Engine | بررسی مقادیر جدول در بازی Crawford و Post-Crawford | — | بالا |
| F2 | انتخاب جدول MET استاندارد و افزودن جدول سفارشی | XG2 | Not Started | MET Parser (CSV/JSON) | وارد کردن جدول سفارشی و استفاده از آن در محاسبه MWC | — | بالا |
| F3 | نمایش MWC در Hint و محاسبه اثر Gammon/BG در تصمیم دابل | XG2 | Not Started | Cube Decision Formula | تغییر صحیح نقطه Double/Take با تغییر امتیاز مسابقه | — | بالا |

---

## بخش G: ابزارهای تحلیل پیشرفته

| شناسه | نام قابلیت | مرجع | وضعیت | وابستگی فنی | تست پذیرش (Acceptance Test) | محدودیت احتمالی | سطح اطمینان |
|---|---|---|---|---|---|---|---|
| G1 | **Dice Distribution** (بررسی توزیع احتمالات تاس) | XG2 | Not Started | Dice Stats Calculator | مقایسه توزیع واقعی تاس‌های مسابقه با توزیع تئوری ۳۶تایی | — | بالا |
| G2 | **Elo Calculator** (محاسبه و مقایسه سطح Elo) | XG2 | Not Started | Logistic Elo Formula | محاسبه دقیق شانس برد و تغییر ریتینگ در بازی‌های ۳ تا ۱۱ امتیازی | — | بالا |
| G3 | **Race Formulae** (Keith, Kleinman, Ward, Thorp) | XG2 | Not Started | Race Math Module | تطابق عددی ۴ فرمول با محاسبه مرجع روی ۱۰ موقعیت Race | — | بالا |
| G4 | **Cube Information** (اطلاعات کامل ارزش دابل، ریسک و Gammon Value) | XG2 | Not Started | Cube Breakdown UI | نمایش Double/No-Double، Take/Pass و Market Losers | — | بالا |
| G5 | **Error Navigation** (رفتن مستقیم به اشتباهات مهم) | XG2 / HH | Not Started | Move List Indexer | پرش با کلید میانبر به Blunder بعدی و قبلی | — | بالا |
| G6 | **Auto Mark** (علامت‌گذاری خودکار حرکات برای تحلیل عمیق) | XG2 | Not Started | Threshold Filter | علامت‌گذاری خودکار تمام خطاهای بالای ۰.۰۵۰ در پایان تحلیل | — | بالا |
| G7 | **Manual Dice** (تعیین دستی تاس برای تمرین) | XG2 | Not Started | RNG Override | وارد کردن تاس دستی `6-1` و اعمال حرکت با همان تاس | — | بالا |
| G8 | **Position Setup** (ساخت موقعیت دلخواه روی تخته) | XG2 / HH | Not Started | Interactive Board Editor | چیدمان دلخواه مهره‌ها و تأیید اعتبار قوانین (تعداد ۱۵ مهره) | — | بالا |
| G9 | **XGID** (ورود و خروج شناسه استاندارد موقعیت) | XG2 / HH | Not Started | XGID Codec | Encode/Decode رشته XGID بدون تغییر حتی یک مهره یا امتیاز | — | بالا |
| G10 | **Comments** (درج یادداشت و توضیح برای هر حرکت) | XG2 / HH | Not Started | Match DB / Export | ذخیره یادداشت روی حرکت و بازیابی پس از بستن و باز کردن فایل | — | بالا |

---

## بخش H و I: پروفایل، آمار حرفه‌ای و داشبورد عملکرد

| شناسه | نام قابلیت | مرجع | وضعیت | وابستگی فنی | تست پذیرش (Acceptance Test) | محدودیت احتمالی | سطح اطمینان |
|---|---|---|---|---|---|---|---|
| H1 | **Profile Management** (ساخت چند پروفایل مستقل) | XG2 / HH | Not Started | SQLite Profile DB | ساخت ۲ پروفایل و تفکیک کامل تنظیمات و آمار آن‌ها | — | بالا |
| H2 | ثبت آمار پایه (تعداد مسابقات، برد/باخت، میانگین PR و Error Rate) | XG2 / HH | Not Started | Stats Aggregator | مطابقت میانگین PR پروفایل با میانگین وزنی مسابقات ثبت‌شده | — | بالا |
| H3 | شمارش Blunder، Mistake و Inaccuracy | XG2 / HH | Not Started | Threshold Counter | تطابق شمارنده‌ها با تعداد خطاهای برچسب‌خورده در مسابقات | — | بالا |
| H4 | تفکیک عملکرد **Checker Play** در برابر **Cube Decisions** | XG2 / HH | Not Started | Phase/Type Classifier | نمایش جداگانه Checker PR و Cube PR | — | بالا |
| H5 | تفکیک عملکرد بر اساس فاز (**Opening**, **Middle Game**, **Bear-off**) | XG2 / HH | Not Started | Phase Detector | طبقه‌بندی صحیح موقعیت‌های Race/Bear-off/Contact | — | بالا |
| H6 | تاریخچه مسابقات، بهترین/بدترین عملکرد، پیشرفت زمانی و آمار در برابر حریفان | XG2 / HH | Not Started | History Query Engine | فیلتر کردن تاریخچه بر اساس نام حریف و بازه زمانی | — | بالا |
| I1 | **Game Summary** (خلاصه کامل آماری هر بازی و مسابقه) | XG2 | Not Started | Match Summary Generator | نمایش PR دو طرف، Luck، خطاهای دابل و برترین اشتباهات در یک پنجره | — | بالا |
| I2 | **Performance Analysis** & نمودار **Error Rate Trend** و **PR Trend** | HH / XG2 | Not Started | Charting Library | رندر خط روند با فیلتر بازه زمانی و مقایسه چند مسابقه | — | بالا |
| I3 | نمودارهای **Blunder Histogram** و **Performance by Game Phase** | HH / XG2 | Not Started | Charting Library | نمایش توزیع فراوانی خطاها و نمودار میله‌ای فازها | — | بالا |
| I4 | نمودارهای **Checker/Cube Error**، **Luck**، **Gammon**، **Win Rate** و **Elo Progress** | HH / XG2 | Not Started | Charting Library | رندر تمام نمودارها با داده‌های واقعی بدون خطای NaN | — | بالا |

---

## بخش J تا Q: ورودی/خروجی، تنظیمات، ساعت، Transcribe و معماری

| شناسه | نام قابلیت | مرجع | وضعیت | وابستگی فنی | تست پذیرش (Acceptance Test) | محدودیت احتمالی | سطح اطمینان |
|---|---|---|---|---|---|---|---|
| J1 | Import/Export فرمت‌های باز (`.mat`, `.pos`, `.sgf`, فایل‌های سایت‌های آنلاین) | XG2 / HH | Not Started | Text/SGF Parsers | تست Round-trip روی ۱۰ فایل واقعی از Galaxy/FIBS/GnuBG | تفاوت جزئی فرمت سایت‌ها | بالا |
| J2 | Import فایل‌های **XG Match** (`.xg`, `.xgp`) | XG2 / HH | Not Started | `xgdatatools` Spec (Read-Only) | خواندن موفق فایل‌های تست `.xg` و استخراج حرکات و امتیاز | عدم پشتیبانی از Write باینری `.xg` | متوسط |
| J3 | پشتیبانی از **BGBlitz** (`.bgb`) | XG2 / HH | Not Started | فرمت واسط `.mat`/`.sgf` | وارد کردن خروجی استانداردشده | نبود مستندات رسمی باینری `.bgb` | پایین |
| J4 | خروجی **HTML**، **تصویر تخته (PNG/SVG)**، **گزارش آماری** و **فایل کامل مسابقه** | XG2 | Not Started | HTML/Canvas Exporter | تولید گزارش HTML و تصویر PNG با کیفیت بالا و قابل باز شدن در مرورگر | — | بالا |
| K1 | **Game Settings** (سطح AI، قوانین، Crawford، دابل، نوع مسابقه، زمان) | XG2 / HH | Not Started | Settings Store | اعمال و ذخیره تنظیمات بین جلسات مختلف | — | بالا |
| K2 | **Analysis Settings** (عمق، Two-pass، Search Interval، Rollout، Book، DB، MET) | XG2 | Not Started | Analysis Config | تغییر پارامترها و تأیید اثر آن در تحلیل بعدی | — | بالا |
| K3 | **Sound Settings** (صدای مهره، تاس، ساعت، شدت صدا و پشتیبانی استریو) | XG2 | Not Started | WebAudio / Native Audio | پخش صدای مجزای چپ/راست و تنظیم ولوم | — | بالا |
| K4 | **Layout Settings** (Simple/Expert، تم تاریک/روشن، اندازه تخته، مهره، تاس، انیمیشن، پنل‌ها) | XG2 / HH | Not Started | Theme & Layout Engine | تغییر تم و چیدمان بدون ریستارت برنامه | — | بالا |
| L1 | **ساعت مسابقه** (**Fischer** و **Bronstein**، زمان پایه/اضافه، هشدار، ثبت زمان حرکت) | XG2 | Not Started | High-precision Timer | شبیه‌سازی اتمام زمان و ثبت زمان هر حرکت در تاریخچه | — | بالا |
| M1 | **Transcribe Game** (ثبت دستی موقعیت، تاس، حرکت، اصلاح، ذخیره و ارسال به تحلیل) | HH / XG2 | Not Started | Interactive Transcriber | ثبت دستی یک بازی ۱۰ حرکتی، اصلاح حرکت ۳ و دریافت تحلیل کامل | — | بالا |
| M2 | ماژول مستقل تشخیص موقعیت از **تصویر و ویدئو** | توسعه تکمیلی | Not Started | Computer Vision (ONNX/OpenCV) | تشخیص موقعیت تخته روی تصویر تست استاندارد | حساسیت بالا به زاویه دوربین و نور | پایین |
| N1 | **Simple Mode** (تخته ساده، بهترین حرکت، توضیح فارسی واقعی موتور، درصد برد، هشدار Tutor) | HH | Not Started | Tactical Explainer | بررسی مخفی بودن پیچیدگی‌ها و صحت توضیح فارسی با حرکت واقعی | — | بالا |
| N2 | **Expert Mode** (Equity 4 رقمی، MWC، PR، Rollout، CI، Search Depth، MET) + سوئیچ سریع | XG2 | Not Started | Pro UI Panels | سوئیچ آنی بین دو حالت بدون از دست رفتن وضعیت بازی | — | بالا |
| O1 | طراحی رابط کاربری مستقل (تجربه تخته/Hint نزدیک به HedgeHog + منوهای XG2) | HH + XG2 | Not Started | Custom SVG/Canvas | طراحی ۱۰۰٪ اختصاصی بدون کپی دارایی‌های تجاری | — | بالا |
| P1 | **Engine Adapter** (جداسازی GUI، Capability Discovery، External Process برای GnuBG) | معماری | Not Started | IPC / Adapter Trait | تعویض موتور بین بومی و GnuBG بدون تغییر در UI | — | بالا |
| Q1 | گزارش نهایی Parity و اجرای کامل Acceptance Tests | مدیریت پروژه | Not Started | Test Runner | تأیید تمام موارد قابل اجرا با شواهد تست | — | بالا |

---

## گزارش صریح شفافیت پیاده‌سازی (Feasibility & Transparency Report)

### ۱. قابلیت‌های قابل پیاده‌سازی کامل با منابع آزاد و استانداردهای باز
* منطق کامل قوانین تختهنرد، `XGID` / `GNUBGID`، تمام ۱۰ حالت بازی، ساعت **Fischer & Bronstein**.
* فرمول‌های دقیق ریاضی (`PR`, `MWC`, `MET`, `Keith/Kleinman/Ward/Thorp`, `Elo`, `Dice Distribution`, `Bear-off Exact DP`).
* **Opening Book** با استفاده از داده مالکیت عمومی BGonline (با حفظ و نمایش اجباری نام سازندگان Rollout).
* Import/Export فرمت‌های باز (`.mat`, `.pos`, `.sgf`, فایل‌های متنی سایت‌های آنلاین، `HTML`, `PNG/SVG`, `JSON/CSV`).
* داشبورد ۱۰ نموداره، پروفایل‌های چندگانه، `Ironman Mode`، `Transcribe Game` دستی، و رابط کاربری دوحالته `Simple/Expert`.
* اتصال اختیاری به **GNU Backgammon** از طریق **External Process Integration** (به‌عنوان مرجع و موتور کمکی).

### ۲. قابلیت‌های نیازمند توسعه موتور اختصاصی (In-House Engine Development)
* **شبکه عصبی بومی (Native Neural Network):** آموزش یا پیاده‌سازی وزن‌های مستقل و باکیفیت برای موقعیت‌های Contact، Race و Backgame (بدون استفاده از کد یا وزن‌های XG یا GnuBG).
* **موتور جستجوی سریع `1-ply` تا `5-ply+`:** پیاده‌سازی بهینه در Rust با AVX2، Move Filtering و Cache تا ۲ گیگابایت.
* **موتور Rollout مستقل:** پیاده‌سازی دقیق **Variance Reduction**، **Stratified Sampling**، توقف پویای CI و Checkpoint Pause/Resume.
* **موتور توضیح‌دهنده فارسی (Tactical Explainer):** استخراج بردار ویژگی از تخته و تولید متن آموزشی دقیق فارسی بدون حدس.

### ۳. قابلیت‌هایی که به دلیل نبود مستندات یا محدودیت فنی ممکن است به تطبیق ۱۰۰٪ نرسند
* **نوشتن کامل فرمت باینری `.xg` (XG2 Write):** ساختار باینری `.xg` اختصاصی است؛ تنها بخش‌های مستندشده در مرجع عمومی `xgdatatools` برای **خواندن (Import)** پشتیبانی می‌شوند.
* **فرمت باینری اختصاصی `.bgb` (BGBlitz):** به دلیل نبود مستندات باز، پشتیبانی مستقیم آن تضمین نمی‌شود و از فرمت واسط `.mat`/`.sgf` استفاده خواهد شد.
* **برابری قدرت موتور در روز اول با XG2 (به‌ویژه در Backgameهای نادر و `5-ply+`):** قدرت موتور بومی باید به‌صورت تدریجی و با Benchmark واقعی اثبات شود و در نسخه اولیه نمی‌توان ادعای برابری با موتور بالغ XG2 کرد.
* **تشخیص موقعیت از تصویر و ویدئو (M2):** به‌عنوان ماژول مستقل و آزمایشی در فاز نهایی قرار دارد و دقت آن در شرایط نوری/زاویه‌های غیراستاندارد محدود خواهد بود.


**تغییر بعدی در Tutor:** پیاده‌سازی Match Play MWC در commit `a4b9187` اضافه شد؛ تست‌های Rust برای انتخاب حرکت برتر بر اساس MWC و رد کردن MWC نامعتبر نیز اضافه شده‌اند. نتیجهٔ CI این commit باید پیش از اعلام تأیید نهایی بررسی شود.
