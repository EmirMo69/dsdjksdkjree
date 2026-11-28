# سند طراحی Phase 4: شبکه عصبی بومی، داده آموزشی و معماری موتور جستجو

> **وضعیت:** سند طراحی پیش از کدنویسی — تا پیش از تأیید نهایی این سند، هیچ کد شبکه عصبی نوشته نخواهد شد.

---

## ۱. معماری شبکه عصبی بومی و تفکیک رژیم‌های بازی (`Contact` / `Race` / `Backgame`)

یک شبکه عصبی واحد در موقعیت‌های خاص تختهنرد (به‌ویژه Raceهای خالص و Backgameهای عمیق) دچار تداخل گرادیان می‌شود. بنابراین موتور بومی به‌صورت **کاملاً مستقل (Clean-Room)** از **۳ شبکه تخصصی (Regime-Specific Networks)** استفاده می‌کند که بر اساس یک طبقه‌بند قطعی روی تخته انتخاب می‌شوند:

| رژیم (Regime) | شرط طبقه‌بندی قطعی (`BoardClassifier`) | تمرکز معماری شبکه | تعامل با پایگاه‌های دیگر (فاز ۵) |
|---|---|---|---|
| **1. Race Network** | هیچ تماس ممکنی بین مهره‌های دو طرف وجود ندارد (`max_white_pt < min_black_pt` و هر دو Bar خالی) | لایه ورودی متمرکز بر توزیع Pip، شکاف‌ها و تعداد مهره‌های خانه آخر | در موقعیت‌های $\le 6$ مهره با `Bear-off Exact DB` جایگزین می‌شود |
| **2. Backgame Network** | تماس وجود دارد **و** حداقل یکی از طرفین دارای $\ge 2$ لنگر (`Anchor` با $\ge 2$ مهره) در خانه حریف (۱۹ تا ۲۴) همراه با موقعیت Crashed/عقب‌افتاده است | ظرفیت بیشتر لایه‌های میانی برای ارزیابی Timing، خطر گمن/بک‌گمن و حفظ لنگر | مستقل از Race |
| **3. Contact Network** | سایر موقعیت‌های دارای تماس (Opening، Blitz، Holding، Prime-vs-Prime) | ارزیابی دقیق Blotها، Primeها، شانس زدن و کنترل زمین | بزرگ‌ترین سهم داده‌های آموزشی |

### توپولوژی پیشنهادی شبکه (MLP با Residual Skip Connections)
* **ورودی:** بردار ویژگی‌های نرمال‌سازی‌شده (~۲۲۰ تا ۲۶۰ ویژگی `f32`) از دید **Player-on-Roll**.
* **بدنه شبکه (Backbone):**
  - `Input -> Linear(D_in, 256) + LayerNorm + SiLU`
  - `2 × Residual Block (256 -> 256 با SiLU و LayerNorm)` (در Contact/Backgame؛ و شبکه سبک‌تر `128` نورونی در Race).
* **سر خروجی (Output Head):** `Linear(256, 6) + Softmax` برای تولید ۶ احتمال پیشامدهای مجزا.

---

## ۲. ساختار ورودی شبکه و خروجی‌های احتمالاتی و Equity

### ۲.۱. رمزگذاری ورودی تخته (Input Feature Vector — از دید Player-on-Roll)
1. **رمزگذاری تعداد مهره در هر خانه (`24 × 2 × 4 = 192` ویژگی):** ۴ نورون آستانه‌ای برای هر خانه و هر بازیکن ($c \ge 1, c \ge 2, c \ge 3, \max(0, c-3)/2$).
2. **مهره‌های Bar و خارج‌شده (`4` ویژگی):** `bar_self / 2.0`، `bar_opp / 2.0`، `off_self / 15.0`، `off_opp / 15.0`.
3. **ویژگی‌های تاکتیکی و ساختاری قطعی (~۲۴ ویژگی):** `pip_self`، `pip_opp`، اختلاف Pip، طول `Prime`، تعداد `Blot` و `direct_hit_shots / 36.0`، خانه‌های Home Board و تعداد لنگرها.

### ۲.۲. خروجی‌های احتمالاتی و تضمین ریاضی قرارداد `ProbabilityVector`
شبکه ۶ پیشامد مجزا را با `Softmax` پیش‌بینی می‌کند: $(q_{\text{W1}}, q_{\text{WG}}, q_{\text{WBG}}, q_{\text{L1}}, q_{\text{LG}}, q_{\text{LBG}})$ با $\sum q_i = 1,\; q_i \ge 0$.
تبدیل قطعی به قرارداد ۵تایی پروژه:
* $p_0 = q_{\text{W1}} + q_{\text{WG}} + q_{\text{WBG}}$
* $p_1 = q_{\text{WG}} + q_{\text{WBG}}$
* $p_2 = q_{\text{WBG}}$
* $p_3 = q_{\text{LG}} + q_{\text{LBG}}$
* $p_4 = q_{\text{LBG}}$

بنابراین قیود $0 \le p_2 \le p_1 \le p_0 \le 1$ و $0 \le p_4 \le p_3 \le 1 - p_0 \le 1$ به‌صورت جبری تضمین می‌شوند و **Cubeless Money Equity** برابر $(2p_0 - 1) + (p_1 - p_3) + (p_2 - p_4)$ است.

---

## ۳. منابع داده آموزشی، روش تولید و بررسی مجوزها
* **منع کامل کپی وزن‌ها یا دیتاست‌های دارای محدودیت حقوقی:** هیچ وزنی از `eXtreme Gammon` یا فایل‌های `.weights` پروژه `GNU Backgammon` (GPLv3) کپی یا تبدیل نمی‌شود.
* **خط لوله تولید داده Clean-Room:**
  1. **نسل ۰:** `Self-Play` + **TD($\lambda$)** برای یادگیری اولیه بدون نیاز به دیتاست خارجی.
  2. **نسل ۱ تا $K$:** `Iterative Policy Improvement` با Rolloutهای کوتاه‌مدت بدون بایاس روی موقعیت‌های نمونه‌برداری‌شده برای تولید برچسب‌های ۶تایی دقیق.
  3. **متوازن‌سازی رژیم‌ها:** نمونه‌برداری هدفمند از موقعیت‌های Backgame و Race برای جلوگیری از کمبود داده در شبکه‌های تخصصی.

---

## ۴. تفکیک داده‌های آموزش، اعتبارسنجی و آزمون (جلوگیری از Data Leakage)
* **تفکیک در سطح بازی (Game-Level Split):** ۸۰٪ آموزش، ۱۰٪ اعتبارسنجی، ۱۰٪ آزمون داخلی. هیچ دو موقعیتی از یک دست بازی در دو مجموعه متفاوت قرار نمی‌گیرند.
* **حذف تکراری‌ها با `XGID` Board Key:** هیچ وضعیت موجود در Validation، Test یا `Blind Benchmark Corpus` در مجموعه Train حضور نخواهد داشت.

---

## ۵. روش آموزش، توابع Loss و کالیبراسیون خروجی‌ها
* **Loss ترکیبی:** $\mathcal{L} = \mathcal{L}_{\text{CrossEntropy}}(\mathbf{q}_{\text{pred}}, \mathbf{q}_{\text{target}}) + \alpha \cdot \mathcal{L}_{\text{Huber}}(E_{\text{pred}}, E_{\text{target}})$.
* **بهینه‌ساز:** `AdamW` با Cosine Annealing و Early Stopping.
* **کالیبراسیون:** تنظیم **Temperature Scaling ($T$)** روی مجموعه Validation و سنجش **Expected Calibration Error (ECE)**.

---

## ۶. معیارهای مقایسه با GNUbg و روش سنجش دقت و قدرت بازی
مطابق [benchmark_and_acceptance_test_plan.md](file:///c:/Users/Emir/Desktop/Project/backgammon-studio/docs/benchmark_and_acceptance_test_plan.md):
* **MAED**، **Best-Move Agreement (%)**، **Top-2 Agreement (%)**، **Critical Position Error Rate**، و **تورنمنت Elo با بازی‌های Duplicate Dice و 95% CI** در برابر `GNUbg`.
* **قاعده عدم ادعا:** تا زمان ثبت نتایج واقعی و پاس شدن این معیارها، هیچ ادعای هم‌سطحی با GNUbg یا XG2 مطرح نمی‌شود.

---

## ۷. عملکرد استنتاج روی CPU و سخت‌افزار ویندوز
* استنتاج خالص `f32` در Rust بدون نیاز به Python/PyTorch/CUDA در فایل اجرایی ویندوز، با بهینه‌سازی Cache-friendly و SIMD (AVX2 با Fallback خودکار به SSE2) و حافظه زیر ۲۰ مگابایت برای هر ۳ شبکه.

---

## ۸. برنامه توسعه مرحله‌ای Phase 4
* **Phase 4A:** `BoardClassifier` + `FeatureEncoder` + موتور استنتاج خالص Rust + تست واحد قراردادها.
* **Phase 4B:** اسکریپت‌های Clean-Room Self-Play / TD($\lambda$) + آموزش PyTorch + کالیبراسیون `ECE`.
* **Phase 4C:** جستجوی چندسطحی (`1-ply` تا `5-ply+` Expectiminimax + Move-filter Pruning + Transposition Cache) + اتصال **Variance Reduction** به Rollout.
* **Phase 4D:** اجرای کامل Benchmark Suite مستقل در برابر `GNU Backgammon` (`MAED`, `Top-1/Top-2`, `Critical Error`, `Elo ± CI`).
