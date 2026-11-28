# سند طراحی Phase 4 (نسخه بازبینی‌شده — Revision 1)

> **وضعیت:** سند طراحی پیش از کدنویسی. هیچ کد Rust، Python، TypeScript یا فایل اجرایی جدیدی ایجاد نشده است و تا تأیید نهایی این سند، Phase 4A آغاز نخواهد شد.

---

## ۱. طبقه‌بندی قطعی موقعیت (`BoardClassifier`)

### ۱.۱. مبنای Canonical در `board.rs`
مطابق `src-tauri/src/core/board.rs`:
- آرایه `points[0..24]` به‌صورت Canonical ذخیره می‌شود:
  - اندیس `0` = خانه ۱ سفید (خانه ۲۴ سیاه)؛ اندیس `23` = خانه ۲۴ سفید (خانه ۱ سیاه).
  - مقادیر مثبت (`> 0`) = مهره‌های **سفید** (حرکت از `23` به سمت `0` و خروج زیر `0`).
  - مقادیر منفی (`< 0`) = مهره‌های **سیاه** (حرکت از `0` به سمت `23` و خروج بالای `23`).
- `bar[0]` = سفید روی Bar (ورود در `23..=18`)؛ `bar[1]` = سیاه روی Bar (ورود در `0..=5`).

### ۱.۲. شرط دقیق Race (عدم تماس) بر اساس اندیس Canonical
تعریف اندیس بیشینه سفید و کمینه سیاه:
- اگر `bar[0] > 0` باشد: `max_white_idx = Some(24)`؛ در غیر این صورت `max { i in 0..24 | points[i] > 0 }` (`None` اگر همه سفیدها خارج شده باشند).
- اگر `bar[1] > 0` باشد: `min_black_idx = Some(-1)`؛ در غیر این صورت `min { i in 0..24 | points[i] < 0 }` (`None` اگر همه سیاهها خارج شده باشند).

**شرط قطعی Race:**
- بازی تمام نشده باشد و (`bar[0] == 0 && bar[1] == 0`) و (`max_white_idx < min_black_idx`) (یا یکی از طرفین تمام مهره‌هایش را خارج کرده باشد).
- از آنجا که سفید از اندیس بزرگ به کوچک (`23 -> 0`) و سیاه از اندیس کوچک به بزرگ (`0 -> 23`) حرکت می‌کند، به محض اینکه `max_white_idx < min_black_idx` برقرار شود، **هیچ‌یک از دو طرف از نظر فیزیکی امکان رسیدن به خانه طرف مقابل یا زدن آن را ندارد**.
- اگر `max_white_idx > min_black_idx` باشد (حتی اگر یکی از طرفین فقط روی خانه ۲تایی حریف گیر افتاده باشد و فقط یک طرف امکان زدن داشته باشد)، موقعیت همچنان **Contact** است.

### ۱.۳. تعریف عددی و قطعی Backgame (بدون اصطلاحات مبهم)
اگر `is_race == false` باشد، برای هر بازیکن $P \in \{\text{White}, \text{Black}\}$ مقادیر زیر از روی `board.relative_at(P, pt)` محاسبه می‌شوند:
- `anchors(P)` = تعداد خانه‌های `19..=24` (نسبی بازیکن $P$) که `relative_at(P, pt) >= 2`.
- `deep_checkers(P)` = `bar[P] + sum(max(0, relative_at(P, pt)) for pt in 13..=24)`.
- `pip_deficit(P)` = `pip_count(P) as i32 - pip_count(P.opponent()) as i32`.

**شرط قطعی `is_backgame`:** برای حداقل یکی از دو طرف:
`(anchors(P) >= 2) || (anchors(P) >= 1 && deep_checkers(P) >= 4 && pip_deficit(P) >= 35)`

### ۱.۴. ترتیب اولویت طبقه‌بندی
1. `if is_race(board) -> Regime::Race`
2. `else if is_backgame(board) -> Regime::Backgame`
3. `else -> Regime::Contact`

### ۱.۵. مجموعه تست‌های الزامی برای `BoardClassifier` (پیاده‌سازی در Phase 4A)
1. موقعیت شروع استاندارد $\rightarrow$ `Contact`
2. Race قطعی (`max_white_idx = 5`, `min_black_idx = 18`, `bar = [0,0]`) $\rightarrow$ `Race`
3. آخرین موقعیت Contact (`points[7] = 1`, `points[6] = -1`) $\rightarrow$ `Contact`
4. موقعیت مرزی یک‌طرفه (سفید در `7` و خانه `6` سیاه ۲تایی بسته است) $\rightarrow$ `Contact`
5. موقعیت دارای مهره روی Bar (`bar[0] = 1`, حتی اگر تمام مهره‌های دیگر در خانه خودی باشند) $\rightarrow$ `Contact`
6. Backgame کلاسیک ۲ لنگره (`1-3` یا `2-3`) $\rightarrow$ `Backgame`
7. Backgame یک‌لنگری با `deep_checkers >= 4` و `pip_deficit >= 35` $\rightarrow$ `Backgame`

---

## ۲. قرارداد `FeatureEncoder` (دقیقاً `D_checker = 224` بُعد)

تمام ویژگی‌ها به دید **Player-on-Roll (`Self`)** در برابر حریف (`Opp`) چرخش داده می‌شوند:

| بازه اندیس | تعداد بُعد | نام گروه ویژگی‌ها | دامنه و فرمول نرمال‌سازی | کاربرد (Checker / Cube) |
|---|---|---|---|---|
| `0..96` | `96` | مهره‌های `Self` در ۲۴ خانه (`pt = 1..=24`) | ۴ نورون برای هر خانه: $1_{c\ge1},\; 1_{c\ge2},\; 1_{c\ge3},\; \max(0, c-3)/2.0$ | Checker Eval |
| `96..192` | `96` | مهره‌های `Opp` در ۲۴ خانه (`Self`-relative) | ۴ نورون آستانه‌ای مشابه برای مهره‌های حریف | Checker Eval |
| `192..196` | `4` | `Bar` و `Off` | `bar_self/2.0`, `bar_opp/2.0`, `off_self/15.0`, `off_opp/15.0` | Checker Eval |
| `196..200` | `4` | `Pip Count` و Race | `pip_self/200.0`, `pip_opp/200.0`, `clamp((pip_opp-pip_self)/100.0, -2, 2)`, `is_race` | Checker + Cube |
| `200..216` | `16` | ویژگی‌های تاکتیکی و ساختاری | `blots/15`, `direct_hits/36`, `prime/6`, `home_pts/6`, `anchors/6`, `can_bear_off`, `opp_home_checkers/15`, `made_pts/12` (برای هر دو طرف) | Checker + Cube |
| `216..218` | `2` | جهت دید و وضعیت تاس | `216`: `1.0` (Canonical Self-perspective bias), `217`: `dice_active_flag` (`1.0` اگر تاس فعال باشد، `0.0` پیش از تاس) | Checker Eval |
| `218..224` | `6` | زمینه Cube و Match/Money | `log2(cube_val)/6.0`, `cube_owned_self`, `cube_owned_opp`, `is_match_play`, `is_crawford`, `jacoby_active` | Context + Cube |

- **تعداد کل ابعاد ورودی شبکه ارزیابی:** **دقیقاً `224` بُعد (`f32`)**.
- **تفکیک نقش:** ویژگی‌های `0..218` مبنای ارزیابی وضعیت Checker هستند؛ ویژگی‌های `218..224` به شبکه اطلاع می‌دهند که آیا قانون Jacoby یا Crawford فعال است، و تصمیم نهایی Cube در ماژول مستقل **Cube Architecture** (بخش ۴) انجام می‌شود.

---

## ۳. `ProbabilityVector`، Equity و کالیبراسیون `Temperature Scaling`

1. **شبکه فقط ۶ پیشامد مجزا را پیش‌بینی می‌کند** ($\mathbf{z} \in \mathbb{R}^6$ Logits) و **هیچ Head مستقل دومی برای Equity وجود ندارد** تا هیچ‌گاه تناقضی بین احتمال‌ها و Equity رخ ندهد.
2. **ترتیب دقیق اعمال Temperature Scaling ($T > 0$):**
   $$\mathbf{q} = \text{Softmax}(\mathbf{z} / T) = (q_{\text{W1}}, q_{\text{WG}}, q_{\text{WBG}}, q_{\text{L1}}, q_{\text{LG}}, q_{\text{LBG}})$$
   سپس تبدیل قطعی به قرارداد ۵تایی `ProbabilityVector`:
   - `p0 = q_W1 + q_WG + q_WBG`
   - `p1 = q_WG + q_WBG`
   - `p2 = q_WBG`
   - `p3 = q_LG + q_LBG`
   - `p4 = q_LBG`
3. **دقت عددی `f32` در برابر `f64`:** استنتاج شبکه در `f32` انجام شده و در انتها به `f64` تبدیل می‌شود؛ حداکثر خطای جمع `f32` کمتر از `1e-6` است و با نرمال‌سازی $\sum q_i = 1$ و `ProbabilityVector::validate()` (تلورانس `0.002`) کاملاً سازگار است.
4. **تفکیک خروجی‌های Equity:**
   - **Cubeless Money Equity:** $(2p_0 - 1) + (p_1 - p_3) + (p_2 - p_4)$ (در Money + Jacoby و مکعب ۱، گمن/بک‌گمن صفر می‌شود).
   - **Cubeful Equity** و **MWC** منحصراً در `Cube Architecture` محاسبه می‌شوند.

---

## ۴. معماری مستقل تصمیم‌گیری Cube (`CubeDecisionModule`)

> **تصریح:** شبکه عصبی احتمالاتی Cubeless به‌تنهایی جایگزین موتور تصمیم‌گیری Cube نیست.

* **ورودی‌ها:** بردار `ProbabilityVector` از Checker NN/Search، وضعیت مالکیت مکعب (`Center`, `Self`, `Opp`)، مقدار مکعب، قوانین Money (`Jacoby`, `Beaver`) یا Match (`away_self`, `away_opp`, `is_crawford`, `is_post_crawford`, `MET`).
* **منطق محاسبه:**
  - در **Money Game:** استفاده از مدل **Janowski Cubeful Equity** با پارامتر کارایی مکعب ($\lambda$) متناسب با رژیم (`Race` vs `Contact`) برای محاسبه `E_no_double`، `E_double_take` و `E_double_pass = +1.0`.
  - در **Match Play:** ترکیب ۶ احتمال پیامد با جدول `MET` (به شرط `MetLookupStatus != Unavailable`) برای محاسبه `MWC_no_double`، `MWC_double_take` و `MWC_double_pass`، و تبدیل اختلاف MWC به معادل `EMG`.
* **خروجی:** `NoDouble`, `DoubleTake`, `DoublePass`, یا `TooGood` به همراه `cubeful_equity_diff`.

---

## ۵. داده‌های آموزشی، مسئله شروع سرد (Cold Start) و برچسب‌ها

1. **ایجاد اولین سیاست (نسل ۰):** از سیاست ابتکاری فعلی پروژه (`Heuristic Playout Policy`) به‌همراه جستجوی `1-ply` (۰ نگاه به جلو) برای تولید ۵۰,۰۰۰ دست بازی اولیه استفاده می‌شود.
2. **روند TD($\lambda$):** وزن‌های اولیه روی بازی‌های نسل ۰ با یادگیری تفاوت زمانی **TD($\lambda = 0.7$)** آموزش می‌بینند تا تابع ارزش پیوسته شکل بگیرد؛ سپس در نسل‌های ۱ تا $K$، هر نسل جایگزین سیاست قبلی در Self-Play می‌شود (**Iterative Policy Improvement**).
3. **نقش Rollout ابتکاری فعلی:** خروجی `Heuristic Playout Policy` فعلی **به‌هیچ‌وجه «برچسب دقیق» یا «Rollout بدون بایاس» معرفی نمی‌شود**؛ این سیاست دارای بایاس ابتکاری است و فقط برای Bootstrap اولیه یا تولید داده‌های کمکی با ثبت صریح منشأ استفاده می‌گردد.
4. **تفاوت برچسب‌ها و متادیتای اجباری هر نمونه:**
   - هر رکورد آموزشی دارای فیلدهای اجباری زیر است: `label_source` (`GameOutcome` | `TD_Lambda` | `Rollout_Stat`), `sample_count`, `uncertainty_ci_half`, `generator_policy_version`, `seed`, `model_version`.
5. **مجوزها و منشأ:** ۱۰۰٪ داده‌ها توسط موتور خودمان تولید می‌شوند (Public/In-House Clean-Room) و ابزار آموزشی `PyTorch` (BSD-3-Clause) صرفاً در اسکریپت‌های آموزش آفلاین استفاده می‌شود.

---

## ۶. جلوگیری از نشت اطلاعات (Data Leakage) و محافظت از Blind Corpus

1. **تفکیک دو کلید مستقل:**
   - **`BoardKey` (26 کاراکتر تخته در XGID + جهت):** برای جلوگیری از نشت ساختارهای تخته مشابه بین مجموعه Train و مجموعه‌های Validation / Test / Blind Benchmark.
   - **`FullStateKey` (BoardKey + Turn + Dice + Cube Value/Owner + Match Score + Crawford/Jacoby):** برای حذف نمونه‌های تکراری دقیق درون یک مجموعه.
2. **تقسیم در سطح بازی (`Game-Level Group Split`):** ۸۰٪ Train / ۱۰٪ Validation / ۱۰٪ Test؛ تمام موقعیت‌های یک دست بازی منحصراً در یک گروه قرار می‌گیرند.
3. **حذف تکراری بین مجموعه‌ها:** پس از Group Split، هر نمونه Train که `BoardKey` آن در Validation، Test یا Blind Benchmark ظاهر شود از Train حذف می‌گردد.
4. **محافظت از `Blind Benchmark Corpus`:** این مجموعه در یک مسیر جداگانه و قفل‌شده (`benchmarks/blind_corpus_v1.jsonl` با هش SHA-256 ثبت‌شده) نگهداری می‌شود و **هرگز** در اسکریپت‌های آموزش، تنظیم Hyperparameter یا Temperature Scaling استفاده نمی‌شود.

---

## ۷. قرارداد فایل مدل (`Model Artifact`) و اجرای Phase 4A

قالب باینری مستقل `.bgmodel` (یا `safetensors` + هدر JSON با Checksum):
- `format_version`: `"1.0"`
- `model_version`: شناسه نسخه مدل (مثلاً `"native-nn-v0.1"`)
- `feature_schema_version`: `"fe-224-v1"` (در صورت عدم تطابق با کد Rust، بارگذاری رد می‌شود)
- `regime_id`: `"Contact"` | `"Race"` | `"Backgame"`
- `layer_spec`: ترتیب دقیق لایه‌ها، ابعاد و توابع فعال‌سازی (`LayerNorm`, `SiLU`, `Linear`)
- `weights_and_biases`: تنسورهای `f32` (Little-Endian)
- `normalization_params`: بردارهای `mean/scale` (در صورت نیاز)
- `temperature`: مقدار `f32` برای کالیبراسیون Softmax
- `sha256_checksum`: بررسی یکپارچگی کل فایل پیش از بارگذاری.

**وضعیت Phase 4A بدون وزن آموزش‌دیده:**
در Phase 4A فقط `BoardClassifier`، `FeatureEncoder (224-dim)` و لودر/استنتاج `.bgmodel` ساخته و با وزن‌های تست مصنوعی در تست واحد آزمایش می‌شوند. در UI و موتور اصلی، تا زمانی که یک فایل مدل آموزش‌دیده و کالیبره‌شده معتبر وجود نداشته باشد، `NativeNnAdapter` وضعیت `is_ready = false` گزارش می‌دهد و **هیچ ارزیابی ساختگی به کاربر نمایش نمی‌دهد**.

---

## ۸. معماری جستجو (`Expectiminimax` و محدودیت Pruning)

- **گره‌های درخت:**
  - `Decision Node` (نوبت بازیکن با تاس مشخص): انتخاب حرکت بیشینه‌کننده Equity/MWC برای بازیکن در نوبت.
  - `Chance Node` (تاس بعدی): میانگین وزن‌دار روی ۲۱ ترکیب متمایز تاس با وزن $w_k \in \{1/36, 2/36\}$.
- **تعریف Ply:** مطابق قرارداد داخلی ما، `1-ply` = ۰ رول نگاه به جلو (ارزیابی مستقیم `Decision Node`)؛ `2-ply` = ۱ رول نگاه به جلو (`Decision -> Chance -> Decision`)؛ `3-ply` = ۲ رول نگاه به جلو. (همواره همراه با `lookahead_rolls` گزارش می‌شود تا با شمارش ۰-پایه `GNUbg` اشتباه نشود).
- **Move Ordering & Pruning:** حرکات ابتدا در سطح `1-ply` رتبه‌بندی می‌شوند. **Beam / Move-Filter Pruning** فقط در عمق `3-ply+` مجاز است و با نگه‌داشتن $K$ حرکت برتر + تمام حرکات در فاصله $\Delta E \le \delta_{\text{prune}}$ انجام می‌شود؛ معیار خطای Pruning = حداکثر افت Best-Move Agreement در برابر جستجوی بدون Pruning روی مجموعه Validation (`< 0.5%`).
- **Transposition Table:** کلید جدول = هش ۶۴ بیتی `FullStateKey + remaining_lookahead_rolls`.
- **تعامل با Rollout VR:** اتصال **Variance Reduction (Control Variates)** به Rollout **ممنوع** است تا زمانی که مدل در Phase 4B کالیبره شود و کاهش واریانس و نبود بایاس آن در Phase 4C با آزمایش کنترل‌شده اثبات گردد.

---

## ۹. مرز دقیق زیرفازها و معیارهای پذیرش

| زیرفاز | محدوده مجاز | معیار پذیرش |
|---|---|---|
| **Phase 4A** | فقط `BoardClassifier`، `FeatureEncoder (224-dim)` و `ModelLoader/Inference` در Rust (بدون آموزش و بدون Search پیشرفته) | پاس شدن تست‌های مرزی Classifier، بررسی دقیق ابعاد ۲۲۴، تضمین Softmax $\rightarrow$ `ProbabilityVector`، رد Checksum خراب |
| **Phase 4B** | تولید داده Clean-Room، آموزش PyTorch، کالیبراسیون Temperature (`ECE`) و صدور فایل `.bgmodel` | ثبت گزارش Loss، `ECE` کالیبراسیون روی Validation و نبود نشت `BoardKey` |
| **Phase 4C** | `Expectiminimax (1..5 ply)`، `Transposition Table`، `CubeDecisionModule` و آزمایش کنترل‌شده VR در Rollout | تست خطای Pruning (`< 0.5%`) و اثبات تجربی کاهش واریانس VR |
| **Phase 4D** | اجرای `Blind Benchmark Corpus` در برابر `GNUbg` (`MAED`, `Top-1/2`, `Critical Error`, `Elo ± CI`) | ثبت گزارش رسمی عددی بدون ادعای پیش‌فرض |

### تصمیم‌های قطعی، فرضیات حل‌نشده و ریسک‌ها
* **تصمیم قطعی:** تفکیک ۳ رژیم، ورودی دقیق ۲۲۴ بُعدی، خروجی ۶تایی Softmax بدون Head دوم Equity، استنتاج خالص Rust `f32`.
* **ریسک اصلی:** کیفیت پایین بازی در نسل ۰ (`Cold Start`) یا کمبود داده در رژیم Backgame؛ راه‌حل: نمونه‌برداری هدفمند و آموزش تدریجی TD($\lambda$).
* **فرض حل‌نشده:** اندازه بهینه شبکه (`128` vs `256` نورون) برای تعادل سرعت CPU و دقت، که در Phase 4A/4B با پروفایلینگ واقعی تعیین می‌شود.
