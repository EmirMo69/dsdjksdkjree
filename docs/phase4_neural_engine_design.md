# سند طراحی Phase 4 (نسخه بازبینی‌شده — Revision 2)

> **وضعیت:** سند طراحی پیش از کدنویسی. هیچ فایل کد، تست اجرایی، اسکریپت آموزشی یا فایل مدل ایجاد نشده است و Phase 4A همچنان متوقف است.

---

## ۱. طبقه‌بندی قطعی موقعیت (`BoardClassifier` — نسخه اول Heuristic)

### ۱.۱. مبنای Canonical در `board.rs`
- آرایه `points[0..24]`: اندیس `0` خانه ۱ سفید (۲۴ سیاه) و اندیس `23` خانه ۲۴ سفید (۱ سیاه).
- مقادیر مثبت (`> 0`) = سفید (حرکت `23 -> 0` و خروج زیر `0`)؛ مقادیر منفی (`< 0`) = سیاه (حرکت `0 -> 23` و خروج بالای `23`).
- `bar[0]` = سفید روی Bar (ورود در `23..=18`)؛ `bar[1]` = سیاه روی Bar (ورود در `0..=5`).

### ۱.۲. شرط قطعی Race (عدم تماس)
- `max_white_idx`: اگر `bar[0] > 0` باشد `Some(24)`؛ در غیر این صورت `max { i in 0..24 | points[i] > 0 }`.
- `min_black_idx`: اگر `bar[1] > 0` باشد `Some(-1)`؛ در غیر این صورت `min { i in 0..24 | points[i] < 0 }`.
- **شرط Race:** بازی تمام نشده، `bar[0] == 0 && bar[1] == 0`، و (`max_white_idx < min_black_idx` یا یکی از طرفین تمام ۱۵ مهره خود را خارج کرده باشد).
- در هر وضعیت دیگری (`max_white_idx > min_black_idx` یا وجود مهره روی Bar)، موقعیت دارای تماس است.

### ۱.۳. طبقه‌بند Backgame (Heuristic Regime Classifier نسخه ۱)
> **تصریح:** قاعده زیر یک **Heuristic Regime Classifier نسخه اول** برای مسیریابی به شبکه تخصصی است، نه یک تعریف جهانشمول از Backgame.
> **تقارن:** این طبقه‌بندی نسبت به جابه جایی رنگ سفید و سیاه (`swap_colors`) **کاملاً متقارن** است (`classify(B) == classify(swap_colors(B))`).

اگر `is_race == false` باشد، برای هر بازیکن $P \in \{\text{White}, \text{Black}\}$:
- `anchors(P)` = تعداد `pt in 19..=24` (نسبی $P$) با `relative_at(P, pt) >= 2`.
- `deep_checkers(P)` = `bar[P] + sum_{pt=13..=24} max(0, relative_at(P, pt))`.
- `pip_deficit(P)` = `pip_count(P) as i32 - pip_count(P.opponent()) as i32`.
- **شرط Heuristic Backgame:** برای حداقل یکی از دو طرف:
  `(anchors(P) >= 2) || (anchors(P) >= 1 && deep_checkers(P) >= 4 && pip_deficit(P) >= 35)`

**اولویت طبقه‌بندی:** `Race` $\rightarrow$ `Backgame` $\rightarrow$ `Contact`.

### ۱.۴. سناریوهای تست مثبت و منفی `BoardClassifier` (همگی با ۱۵ مهره معتبر برای هر دو طرف)
1. **شروع استاندارد** $\rightarrow$ `Contact`.
2. **Race قطعی** (`points[5]=15`, `points[18]=-15`) $\rightarrow$ `Race`.
3. **آخرین موقعیت Contact** (`points[7]=1, points[0]=14`, `points[6]=-1, points[23]=-14`) $\rightarrow$ `Contact`.
4. **مرزی یک‌طرفه** (`points[7]=1, points[0]=14`, `points[6]=-2, points[23]=-13`) $\rightarrow$ `Contact`.
5. **مهره روی Bar** (`bar[0]=1, points[0]=14`, `points[23]=-15`) $\rightarrow$ `Contact`.
6. **تست منفی — Holding Game با ۱ لنگر** (`points[19]=2, points[5]=13` در برابر `points[18]=-15`؛ `anchors=1`, `deep_checkers=2 < 4`) $\rightarrow$ `Contact` (نه `Backgame`).
7. **تست منفی — Prime-vs-Prime بدون ۲ لنگر** (ساخت ۳ خانه متوالی در `5..=7` و ۱ لنگر در `20` با `deep_checkers=2`) $\rightarrow$ `Contact` (نه `Backgame`).
8. **تست منفی — دو لنگر خارج از خانه حریف** (لنگر در `18` و `20`؛ `18` خارج از `19..=24` است پس `anchors=1`) $\rightarrow$ `Contact` (اگر `deep_checkers < 4`).
9. **Backgame مثبت ۲ لنگره** (`points[23]=2, points[21]=2, points[5]=11`, حریف `points[0]=-2, points[18]=-13`) $\rightarrow$ `Backgame`.
10. **تست تقارن سفید/سیاه:** جابه‌جایی رنگ‌ها در تمام موارد ۱ تا ۹ باید دقیقاً خروجی یکسان بدهد.

---

## ۲. قرارداد `FeatureEncoder` (دقیقاً `D_checker = 222` بُعد `f32`)

### ۲.۱. زمان دقیق فراخوانی Encoder و تکلیف تاس
- `FeatureEncoder` **همیشه روی یک وضعیت ایستا پس از اعمال حرکت قانونی (یا وضعیت پیش از تاس)** و از دید بازیکنی که نوبت بعدی اوست (`Self`) فراخوانی می‌شود؛ یعنی **در لحظه ارزیابی توسط شبکه، تاس جدید هنوز ریخته نشده است**.
- به همین دلیل:
  1. هیچ ویژگی‌ای مربوط به `dice` در بردار ورودی وجود ندارد (تاس قبلاً در `Decision Node` برای تولید `board_after` مصرف شده است).
  2. ویژگی ثابت `1.0` حذف شده است (زیرا تمام لایه‌های `Linear` دارای بردار `bias` قابل آموزش هستند و ثابت `1.0` هیچ اطلاعاتی اضافه نمی‌کند).

### ۲.۲. جدول کامل و دقیق `222` ویژگی (به‌ترتیب اندیس `0..222`)

| اندیس | نام ویژگی | تعریف محاسباتی دقیق (از دید `Self`) | دامنه / نرمال‌سازی |
|---|---|---|---|
| `0..96` | `self_points[1..=24][0..4]` | برای هر `pt` از `1` تا `24`، با `c = max(0, relative_at(Self, pt))`: `[c>=1, c>=2, c>=3, max(0, c-3)/2.0]` | `[0.0, 6.0]` |
| `96..192` | `opp_points[1..=24][0..4]` | برای هر `pt` از `1` تا `24`، با `k = max(0, -relative_at(Self, pt))`: `[k>=1, k>=2, k>=3, max(0, k-3)/2.0]` | `[0.0, 6.0]` |
| `192` | `bar_self` | `bar[Self] / 2.0` | `[0.0, 7.5]` |
| `193` | `bar_opp` | `bar[Opp] / 2.0` | `[0.0, 7.5]` |
| `194` | `off_self` | `off[Self] / 15.0` | `[0.0, 1.0]` |
| `195` | `off_opp` | `off[Opp] / 15.0` | `[0.0, 1.0]` |
| `196` | `pip_self_norm` | `clamp(pip_count(Self) / 375.0, 0.0, 1.0)` (سقف تئوری ۱۵ مهره روی Bar = ۳۷۵) | `[0.0, 1.0]` |
| `197` | `pip_opp_norm` | `clamp(pip_count(Opp) / 375.0, 0.0, 1.0)` | `[0.0, 1.0]` |
| `198` | `pip_diff_norm` | `clamp((pip_count(Opp) - pip_count(Self)) / 200.0, -1.0, 1.0)` | `[-1.0, 1.0]` |
| `199` | `is_race_flag` | `1.0` اگر `Regime::Race`، وگرنه `0.0` | `{0.0, 1.0}` |
| `200` | `blots_self` | تعداد `pt in 1..=24` با `relative_at(Self, pt) == 1`، تقسیم بر `15.0` | `[0.0, 1.0]` |
| `201` | `blots_opp` | تعداد `pt in 1..=24` با `relative_at(Opp, pt) == 1`، تقسیم بر `15.0` | `[0.0, 1.0]` |
| `202` | `direct_hits_against_self` | تعداد جفت‌تاس‌های مرتب `(d1, d2) ∈ {1..6}²` از ۳۶ حالت که در آن `Opp` حداقل یک گام تک‌تاسه قانونی برای زدن یک Blot از `Self` دارد، تقسیم بر `36.0` | `[0.0, 1.0]` |
| `203` | `direct_hits_against_opp` | تعداد جفت‌تاس‌های مرتب `(d1, d2)` از ۳۶ حالت که `Self` یک Blot از `Opp` را با یک گام می‌زند، تقسیم بر `36.0` | `[0.0, 1.0]` |
| `204` | `longest_prime_self` | `min(6, max_consecutive_points(relative_at(Self, pt) >= 2)) / 6.0` | `[0.0, 1.0]` |
| `205` | `longest_prime_opp` | `min(6, max_consecutive_points(relative_at(Opp, pt) >= 2)) / 6.0` | `[0.0, 1.0]` |
| `206` | `home_pts_self` | تعداد `pt in 1..=6` با `relative_at(Self, pt) >= 2`، تقسیم بر `6.0` | `[0.0, 1.0]` |
| `207` | `home_pts_opp` | تعداد `pt in 1..=6` با `relative_at(Opp, pt) >= 2`، تقسیم بر `6.0` | `[0.0, 1.0]` |
| `208` | `anchors_self` | تعداد `pt in 19..=24` با `relative_at(Self, pt) >= 2`، تقسیم بر `6.0` | `[0.0, 1.0]` |
| `209` | `anchors_opp` | تعداد `pt in 19..=24` با `relative_at(Opp, pt) >= 2`، تقسیم بر `6.0` | `[0.0, 1.0]` |
| `210` | `can_bear_off_self` | `1.0` اگر `can_bear_off(Self)`، وگرنه `0.0` | `{0.0, 1.0}` |
| `211` | `can_bear_off_opp` | `1.0` اگر `can_bear_off(Opp)`، وگرنه `0.0` | `{0.0, 1.0}` |
| `212` | `opp_home_checkers_self` | `(bar[Self] + sum_{pt=19..=24} max(0, relative_at(Self, pt))) / 15.0` | `[0.0, 1.0]` |
| `213` | `opp_home_checkers_opp` | `(bar[Opp] + sum_{pt=19..=24} max(0, relative_at(Opp, pt))) / 15.0` | `[0.0, 1.0]` |
| `214` | `made_pts_self` | تعداد `pt in 1..=24` با `relative_at(Self, pt) >= 2`، تقسیم بر `7.0` (حداکثر ۷ خانه با ۱۵ مهره) | `[0.0, 1.0]` |
| `215` | `made_pts_opp` | تعداد `pt in 1..=24` با `relative_at(Opp, pt) >= 2`، تقسیم بر `7.0` | `[0.0, 1.0]` |
| `216` | `cube_log2_norm` | `log2(cube_value) / 6.0` | `[0.0, 1.0]` |
| `217` | `cube_owned_self` | `1.0` اگر `cube.owner == Some(Self)`، وگرنه `0.0` | `{0.0, 1.0}` |
| `218` | `cube_owned_opp` | `1.0` اگر `cube.owner == Some(Opp)`، وگرنه `0.0` | `{0.0, 1.0}` |
| `219` | `is_match_play` | `1.0` اگر `MatchPlay`، وگرنه `0.0` | `{0.0, 1.0}` |
| `220` | `is_crawford` | `1.0` اگر `is_crawford`، وگرنه `0.0` | `{0.0, 1.0}` |
| `221` | `jacoby_active` | `1.0` اگر `MoneyGame && jacoby && cube.value == 1`، وگرنه `0.0` | `{0.0, 1.0}` |

---

## ۳. `ProbabilityVector`، Equity و رفع تناقض Jacoby

1. **تک‌خروجی Softmax:** شبکه فقط Logitهای ۶تایی $\mathbf{z} \in \mathbb{R}^6$ تولید می‌کند؛ پس از اعمال `Temperature Scaling` ($\mathbf{q} = \text{Softmax}(\mathbf{z}/T)$)، بردار ۵تایی `ProbabilityVector` استخراج می‌شود. هیچ Head مستقل دومی برای Equity وجود ندارد.
2. **رفع تناقض قانون Jacoby در Cubeless Money Equity:**
   - **حالت `jacoby_active == true` (`MoneyGame && jacoby && cube_value == 1`):** طبق قانون Jacoby، وقتی مکعب هنوز دوبل نشده است، گمن و بک‌گمن **به‌جای ۲ یا ۳ امتیاز، دقیقاً ۱ امتیاز (هم‌ارز برد/باخت عادی)** حساب می‌شوند. بنابراین:
     $$E_{\text{cubeless, jacoby\_c1}} = p_0 - (1 - p_0) = 2p_0 - 1$$
   - **حالت عادی (`cube_value >= 2` یا `!jacoby`):**
     $$E_{\text{cubeless}} = (2p_0 - 1) + (p_1 - p_3) + (p_2 - p_4)$$
3. **دقت `f32 -> f64`:** استنتاج `f32` در پایان به `f64` تبدیل می‌شود و از `ProbabilityVector::validate()` عبور می‌کند.

---

## ۴. معماری مستقل تصمیم‌گیری Cube (`CubeDecisionModule`)

### ۴.۱. قرارداد واحد Equity
تمام مقادیر Equity در `CubeDecisionModule` برای **Money Game** در واحد **«مکعب جاری $C$»** نرمال‌سازی می‌شوند (به‌طوری که `1.0` واحد = بردن یا باختن به اندازه ارزش فعلی مکعب $C$ است). بنابراین:
- اگر `Self` از $C$ به $2C$ دوبل کند و `Opp` Pass بدهد، `Self` مقدار $+1 \times C$ برنده می‌شود که در واحد نرمال‌سازی‌شده برابر **`+1.0`** است.

### ۴.۲. فرمول‌های Janowski در Money Game
با داشتن $E_{\text{dead}}$ (= `cubeless_money_equity` در حالت غیر-Jacoby؛ و روی مکعب دوبل‌شده $2C$ قانون Jacoby دیگر گمن‌ها را ۱ امتیازی نمی‌کند) و پارامتر کارایی مکعب $\lambda \in [0, 1]$:
- **نقطه Take مکعب مرده:** $TP_0 = \frac{1 - G_{\text{adj}}}{2}$ (برای بازی بدون گمن $0.5$؛ و با در نظر گرفتن نرخ گمن در حالت کلی، **تعیین دقیق $\lambda$ بر اساس رژیم یک فرض حل‌نشده است که باید در Phase 4C با کالیبراسیون روی داده‌های واقعی تثبیت شود** — در مدل خطی Janowski برای حالت پایه بدون گمن: $E_{\text{live}}(p) = \text{piecewise\_linear}(p_0, \lambda)$ و برای حالت‌های دارای گمن از نسخه تعمیم‌یافته گمن-دار استفاده می‌شود و فرمول ساختگی جایگزین آن نمی‌گردد).

### ۴.۳. نگاشت دقیق ۶ پیامد در Match Play به MWC
با امتیاز باقی‌مانده $(a, b)$ و مکعب فعلی $C$:
- **حالت No Double (مکعب $C$):**
  $$\text{MWC}_{\text{ND}} = q_{\text{W1}}\text{MET}(a-C, b) + q_{\text{WG}}\text{MET}(a-2C, b) + q_{\text{WBG}}\text{MET}(a-3C, b) + q_{\text{L1}}\text{MET}(a, b-C) + q_{\text{LG}}\text{MET}(a, b-2C) + q_{\text{LBG}}\text{MET}(a, b-3C)$$
  *(هر منفی شدن به `0` محدود می‌شود: `a.saturating_sub(k*C)` که در `MET` مقدار `1.0` برای `a==0` و `0.0` برای `b==0` برمی‌گرداند. اگر `MET` وضعیت `Unavailable` برگرداند، تصمیم Cube متوقف و خطای `Unavailable` گزارش می‌شود.)*
- **مثال عددی (`a=3, b=3, C=1`):** برد عادی $\rightarrow \text{MET}(2,3)=0.598$؛ گمن $\rightarrow \text{MET}(1,3)=0.751$؛ بک‌گمن $\rightarrow \text{MET}(0,3)=1.000$.
- **حالت Double / Take (مکعب $2C$):** همین فرمول با جایگزینی $C \leftarrow 2C$.
- **حالت Double / Pass:** $\text{MWC}_{\text{DP}} = \text{MET}(a - C, b)$.
- **قواعد تصمیم و مالکیت:**
  - مجوز Double: `!is_crawford && (cube.owner == None || cube.owner == Some(Self)) && cube.value < 64 && (!is_match_play || away_self > cube.value)`.
  - `Opp` Take می‌کند اگر $\text{MWC}_{\text{DT}} \ge \text{MWC}_{\text{DP}}$ (در Money Game اگر `beaver && cube.value < 32` می‌تواند Beaver را نیز بررسی کند).
  - `Self` Double می‌دهد اگر `Opp` Take کند و $\text{MWC}_{\text{DT}} > \text{MWC}_{\text{ND}}$، یا `Opp` Pass کند و $\text{MWC}_{\text{DP}} > \text{MWC}_{\text{ND}}$.
  - `Too Good`: زمانی که `Opp` Pass می‌کند ($\text{MWC}_{\text{DT}} < \text{MWC}_{\text{DP}}$) **اما** $\text{MWC}_{\text{ND}} > \text{MWC}_{\text{DP}}$.

---

## ۵. پروتکل داده‌های آموزشی و رفع ابهام TD($\lambda$)

1. **رفع ابهام نسل ۰ (`Cold Start`):** نسل ۰ از **سیاست ابتکاری فعلی + ارزیابی ایستا (۰ رول نگاه به جلو، یعنی `1-ply` در قرارداد جستجوی این سند / `0-ply` در قرارداد GNUbg)** استفاده می‌کند.
2. **تعداد ۵۰,۰۰۰ بازی نسل ۰:** صرفاً یک **فرض اولیه تجربی** است و کفایت آن پس از ارزیابی Loss و Validation در Phase 4B بررسی می‌شود.
3. **چگونگی تبدیل TD($\lambda$) به هدف آموزشی ۶کلاسه:**
   شبکه بردار ۶احتمالی $\mathbf{q}(s_t) \in \Delta^5$ را پیش‌بینی می‌کند. هدف TD($\lambda$) در گام $t$ یک **بردار ۶بعدی احتمالاتی** از بازده‌های ترکیبی است:
   $$\mathbf{y}_t^{\text{TD}} = (1 - \lambda)\sum_{k=1}^{T-t-1} \lambda^{k-1}\mathbf{q}(s_{t+k}) + \lambda^{T-t-1}\mathbf{e}_{\text{outcome}}$$
   که $\mathbf{e}_{\text{outcome}} \in \{0, 1\}^6$ بردار One-Hot نتیجه واقعی پایان دست بازی است.
4. **تفکیک دقیق برچسب‌ها:**
   - `GameOutcome`: بردار One-Hot نتیجه واقعی بازی (واریانس بالا، بدون بایاس مدل).
   - `TD_Lambda`: بردار ۶تایی ترکیبی میان پیش‌بینی‌های گام‌های بعدی و نتیجه نهایی (کاهش واریانس با بایاس بوت‌استرپ).
   - `Rollout_Stat`: میانگین آماری ۶تایی روی $N$ بازی شبیه‌سازی‌شده با سیاست مشخص و `uncertainty_ci_half` (`1.96 * s / sqrt(N)` یا برچسب `Approximate` در صورت Stratified/Adaptive).
5. **متادیتای اجباری هر نمونه:** `game_id`, `position_id` (هش `FullStateKey`), `player_perspective`, `generator_policy_version`, `model_version`, `label_contract_version` (`"lc-6class-v1"`), `seed`, `sample_count`, `uncertainty_ci_half`, `label_source`.

---

## ۶. `FullStateKey` و `Transposition Table` بدون ابهام

- **`BoardKey`:** فقط شامل `points[0..24]`، `bar[0..2]` و `off[0..2]` (برای جلوگیری از نشت موقعیت‌های تخته مشابه بین Train و Test/Blind Corpus).
- **`FullStateKey`:** شامل تمام فیلدهای مؤثر در ارزش و قوانین وضعیت:
  `(BoardKey, turn, dice, mode, target_score, score[0], score[1], cube.value, cube.owner, cube.offered_by, is_crawford, crawford_used, jacoby, beaver, phase)`.
- **مدیریت Hash Collision در `Transposition Table`:** کلید جدول هش ۶۴ بیتی `(FullStateKey, remaining_lookahead_rolls)` است و در کنار آن **کلید کامل `FullStateKey` در خانه جدول ذخیره و پیش از استفاده مقایسه می‌شود**؛ در صورت Collision هش، ورودی رد و بازمحاسبه انجام می‌شود.

---

## ۷. قرارداد قطعی فایل مدل (`.bgmodel`)

**قالب نهایی انتخاب‌شده:** باینری مستقل **`.bgmodel`** (بدون نیاز به کتابخانه خارجی `safetensors`):

| بخش | اندازه / نوع | توضیح و ترتیب بایت (Little-Endian) |
|---|---|---|
| `magic` | `8 bytes` | `"BGMODEL1"` |
| `sha256_payload` | `32 bytes` | هش SHA-256 محاسبه‌شده روی `[header_len \|\| header_json \|\| tensor_bytes]` (بدون خودارجاعی به `magic` و `sha256_payload`) |
| `header_len` | `u32` (4 bytes LE) | طول بایتی `header_json` |
| `header_json` | `header_len bytes` | JSON شامل: `format_version`, `model_version`, `feature_schema_version ("fe-222-v1")`, `regime_id`, `layer_spec` (نوع لایه، ابعاد ورودی/خروجی، Activation), `mean_opt`, `scale_opt`, `temperature` |
| `tensor_bytes` | متغیر (`f32` LE) | وزن‌ها و بایاس‌های تمام لایه‌ها به ترتیب دقیق `layer_spec` |

- **Loader عمومی مستقل از اندازه لایه‌ها:** لودر Rust ابعاد `layer_spec` را به‌صورت پویا می‌خواند (با شرط `input_dim == 222` و `output_dim == 6`). معماری پایه پیشنهادی برای Phase 4B: `256` نورون برای `Contact/Backgame` و `128` نورون برای `Race`.
- در Phase 4A، در نبود فایل `.bgmodel` معتبر و کالیبره‌شده، `NativeNnAdapter` وضعیت `is_ready = false` برمی‌گرداند و **هیچ عدد ساختگی نمایش نمی‌دهد**.

---

## ۸. معیارهای Search، Pruning و Transposition

- **معیار پذیرش Pruning (`3-ply+`):** روی حداقل **`N >= 500` موقعیت در هر رژیم** (`Race`, `Contact`, `Backgame` — مجموعاً `>= 1,500` موقعیت از مجموعه Validation)، جستجوی Pruned در برابر جستجوی کامل Unpruned در همان عمق نباید بیش از **`0.5%` افت Best-Move Agreement** داشته باشد (با بررسی کران پایین `95% CI >= 99.5%`).
- **محافظت از حرکات حیاتی:** تمام حرکات در فاصله $\Delta E \le 0.050$ از حرکت اول `1-ply` و حداقل `min_keep = 8` حرکت هرگز Prune نمی‌شوند.
- **شرط استفاده از Transposition:** تطابق دقیق `FullStateKey` (برای حذف Collision) + `entry.remaining_lookahead_rolls >= current_remaining_lookahead_rolls`.
- **ممنوعیت VR:** اتصال `Variance Reduction` به Rollout تا زمان اثبات کالیبراسیون مدل و آزمایش کنترل‌شده کاهش واریانس غیرفعال می‌ماند.

---

## ۹. فهرست تصمیم‌های قطعی، فرضیات حل‌نشده و ریسک‌ها

- **تصمیم‌های قطعی:** `D_checker = 222`، حذف ثابت `1.0` و `dice` از ورودی ایستا، قالب `.bgmodel` با Checksum غیرخودارجاعی، `FullStateKey` کامل با بررسی Collision، عدم نمایش هیچ خروجی در نبود مدل معتبر (`is_ready = false`).
- **فرضیات حل‌نشده (نیازمند تعیین در Phase 4B/4C):**
  1. مقادیر دقیق پارامتر کارایی مکعب $\lambda_{\text{regime}}$ در مدل Janowski برای وضعیت‌های دارای گمن.
  2. کفایت `50,000` بازی نسل ۰ برای عبور از Cold Start.
  3. تعادل نهایی بین پهنای لایه `128` و `256` بر اساس پروفایلینگ سرعت CPU ویندوز ۱۱.
- **مرزبندی قطعی:** `Phase 4A` فقط شامل `BoardClassifier`، `FeatureEncoder (222)` و `ModelLoader/Inference` است و هیچ مجوزی برای شروع `4B`، `4C` یا `4D` بدون تأیید مجدد ندارد.
