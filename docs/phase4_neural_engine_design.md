> **وضعیت بایگانی — 2026-12-04:** این سند صرفاً سابقهٔ طراحی نمونهٔ عصبی Phase 4 است. ماژول اجرایی `src-tauri/src/neural` و تست `phase4a_neural.rs` از شاخهٔ انتشار حذف شده‌اند؛ این سند مشخصات قابلیت فعال یا تعهد انتشار نیست.

# سند طراحی Phase 4 (نسخه بازبینی‌شده — Revision 4.2)

> **وضعیت:** Phase 4A (`BoardClassifier`, `FeatureEncoder fe-216-v1`, `.bgmodel` Loader و `NativeNnSkeleton` با قفل امنیتی `is_ready = false`) تکمیل و در کامیت `ce9c5d4` تأیید نهایی شده است. طراحی تفصیلی Phase 4B در [docs/phase4b_training_and_signing_design.md](docs/phase4b_training_and_signing_design.md) ثبت شده است.

---

## ۱. طبقه‌بندی قطعی موقعیت (`BoardClassifier` — نسخه اول Heuristic)

### ۱.۱. مبنای Canonical در `board.rs`
- آرایه `points[0..24]`: اندیس `0` خانه ۱ سفید (۲۴ سیاه) و اندیس `23` خانه ۲۴ سفید (۱ سیاه).
- مقادیر مثبت (`> 0`) = سفید (حرکت `23 -> 0` و خروج زیر `0`)؛ مقادیر منفی (`< 0`) = سیاه (حرکت `0 -> 23` و خروج بالای `23`).
- `bar[0]` = سفید روی Bar (ورود در `23..=18`)؛ `bar[1]` = سیاه روی Bar (ورود در `0..=5`).

### ۱.۲. اعتبارسنجی (`Invalid`)، وضعیت پایانی (`Terminal`) و شرط قطعی Race
- **مرحله اول — اعتبارسنجی وضعیت (`Invalid`):**
  - ابتدا `board.is_valid()` (`total_checkers(White) == 15 && total_checkers(Black) == 15`) بررسی می‌شود.
  - اگر تخته نامعتبر باشد (مثلاً مجموع مهره‌های هر طرف ۱۵ نباشد، حتی اگر مهره‌های روی تخته و Bar خالی باشند)، خروجی **`BoardClassification::Invalid`** برگردانده می‌شود. وضعیت نامعتبر **هرگز** `Terminal` یا `Race` تلقی نمی‌شود.
- **مرحله دوم — تشخیص وضعیت پایانی معتبر (`Terminal`):**
  - تنها پس از عبور از `board.is_valid()`، شرط قطعی `board.is_game_over()` یعنی **`board.off[0] == 15 || board.off[1] == 15`** بررسی می‌شود.
  - در صورت برقراری، خروجی **`BoardClassification::Terminal`** است و مستقیماً توسط `board.outcome()` ارزیابی می‌شود (هرگز به شبکه عصبی ارسال نمی‌شود).
- **رفتار `max_white_idx` و `min_black_idx`:**
  - `max_white_idx`: اگر `bar[0] > 0` باشد `Some(24)`؛ در غیر این صورت `max { i in 0..24 | points[i] > 0 }` (`None` در صورت خالی بودن تخته و Bar).
  - `min_black_idx`: اگر `bar[1] > 0` باشد `Some(-1)`؛ در غیر این صورت `min { i in 0..24 | points[i] < 0 }` (`None` در صورت خالی بودن تخته و Bar).
  - پس از عبور از دو مرحله `Invalid` و `Terminal`، هر دو مجموعه به‌طور قطعی غیرتهی هستند؛ با این حال در صورت مشاهده `None` به‌صورت دفاعی، خروجی **`BoardClassification::Invalid`** برگردانده می‌شود و هرگز وارد `Race` نمی‌شود.
- **شرط قطعی Race:** پس از رد شدن `Invalid` و `Terminal`، اگر `bar[0] == 0 && bar[1] == 0` و `(Some(w_max), Some(b_min))` برقرار بوده و **`w_max < b_min`** باشد، خروجی **`BoardClassification::Regime(Regime::Race)`** است.

### ۱.۳. طبقه‌بند Backgame (Heuristic Regime Classifier نسخه ۱ — Hard Routing)
> **تصریح:** در نسخه ۱، مسیریابی به‌صورت **طبقه بندی سخت (Hard Routing)** انجام می‌شود (`Invalid` $\rightarrow$ `Terminal` $\rightarrow$ `Regime(Race)` $\rightarrow$ `Regime(Backgame)` $\rightarrow$ `Regime(Contact)`). قاعده زیر یک **Heuristic Regime Classifier نسخه اول** است، نه تعریف جهانشمول Backgame.

- **تعریف دقیق `swap_colors(board)` روی نمایش Canonical:**
  - برای هر `i in 0..24`: `swapped.points[i] = -board.points[23 - i]`.
  - `swapped.bar = [board.bar[1], board.bar[0]]` و `swapped.off = [board.off[1], board.off[0]]`.
  - با این تبدیل، `classify(board) == classify(swap_colors(board))` به‌صورت کامل برقرار است.

اگر `is_race == false` باشد، برای هر بازیکن $P \in \{\text{White}, \text{Black}\}$:
- `anchors(P)` = تعداد `pt in 19..=24` (نسبی $P$) با `relative_at(P, pt) >= 2`.
- `deep_checkers(P)` = `bar[P] + sum_{pt=13..=24} max(0, relative_at(P, pt))`.
- `pip_deficit(P)` = `pip_count(P) as i32 - pip_count(P.opponent()) as i32`.
- **شرط Heuristic Backgame:** برای حداقل یکی از دو طرف:
  `((anchors(P) >= 2 && deep_checkers(P) >= 4 && pip_deficit(P) >= 20) || (anchors(P) >= 1 && deep_checkers(P) >= 4 && pip_deficit(P) >= 35))`

**اولویت طبقه‌بندی:** `Invalid` $\rightarrow$ `Terminal` $\rightarrow$ `Regime(Race)` $\rightarrow$ `Regime(Backgame)` $\rightarrow$ `Regime(Contact)`.

### ۱.۴. سناریوهای تست قابل بازتولید (سناریوهای ۱ تا ۱۲ با مجموع دقیق ۱۵ مهره سفید و ۱۵ مهره سیاه؛ سناریوی ۱۳ استثنای عمدی تخته نامعتبر)
*(اندیس‌های ذکرنشده برابر `0` و `bar=[0,0], off=[0,0]` مگر خلاف آن ذکر شود.)*
1. **شروع استاندارد:** `Board::standard()` $\rightarrow$ `Contact`.
2. **Race قطعی:** `points[5]=15, points[18]=-15` (`pip_w=90, pip_b=90`) $\rightarrow$ `Race`.
3. **آخرین موقعیت Contact:** `points[7]=1, points[0]=14, points[6]=-1, points[23]=-14` $\rightarrow$ `Contact`.
4. **مرزی یک‌طرفه:** `points[7]=1, points[0]=14, points[6]=-2, points[23]=-13` $\rightarrow$ `Contact`.
5. **مهره روی Bar:** `bar=[1,0], points[0]=14, points[23]=-15` $\rightarrow$ `Contact`.
6. **تست منفی — Holding ۱-لنگری:** `points[19]=2, points[5]=13, points[18]=-15` (`anchors_w=1, deep_checkers_w=2 < 4`) $\rightarrow$ `Contact`.
7. **تست منفی — ۲ لنگر در خانه حریف بدون عقب‌ماندگی کافی (`pip_deficit < 20`):**
   `points[23]=2, points[21]=2, points[0]=11` (`pip_w=48+44+11=103`),
   `points[18]=-15` (`pip_b=90`, `pip_deficit_w = 13 < 20`) $\rightarrow$ **`Contact`**.
8. **تست منفی — Prime-vs-Prime با ۲ لنگر خارج از خانه حریف:**
   `points[17]=2, points[15]=2, points[5]=3, points[4]=3, points[3]=5` (`anchors_w=0` در `19..=24`),
   `points[6]=-2, points[8]=-2, points[18]=-11` $\rightarrow$ `Contact`.
9. **تست مثبت — Backgame واقعی ۲-لنگری:**
   `points[23]=2, points[21]=2, points[12]=5, points[5]=6` (`pip_w = 2×24 + 2×22 + 5×13 + 6×6 = 193`),
   `points[0]=-2, points[18]=-13` (`pip_b = 2×24 + 13×6 = 126`, `pip_deficit_w = 193 - 126 = 67 >= 20`) $\rightarrow$ **`Backgame`**.
10. **تست تقارن:** برای تمام موارد ۱ تا ۹، `classify(swap_colors(B)) == classify(B)`.
11. **تست پایان بازی سفید (`Terminal`):** `off=[15, 3], points[18]=-12` $\rightarrow$ `BoardClassification::Terminal` (هرگز `Race` نیست).
12. **تست پایان بازی سیاه (`Terminal`):** `off=[2, 15], points[5]=13` $\rightarrow$ `BoardClassification::Terminal` (هرگز `Race` نیست).
13. **تست موقعیت نامعتبر با مجموعه خالی (`Invalid`):** `off=[0, 0], bar=[0, 0], points[18]=-15` (تعداد مهره سفید = `0 != 15` و `max_white_idx == None`) $\rightarrow$ `BoardClassification::Invalid` (هرگز `Terminal` یا `Race` نیست).

---

## ۲. قرارداد `FeatureEncoder` (مستقل از Cube و Match — دقیقاً `D_checker = 216` بُعد `f32`)

### ۲.۱. تصمیم قطعی معماری: جداسازی کامل Checker از Cube و Match
- **شبکه عصبی Checker منحصراً ۶ احتمال پیشامدهای Cubeless بازی (`W1, WG, WBG, L1, LG, LBG`) را از روی وضعیت تخته (`Board`) و نوبت (`Self`) تخمین می‌زند.**
- تمام ویژگی‌های مربوط به `Cube`، `Jacoby`، `Match Play`، `Crawford` و `Match Score` **از ورودی شبکه Checker حذف شده‌اند**؛ تصمیمات Cube و MWC منحصراً در ماژول مستقل `CubeDecisionModule` انجام می‌شوند.
- `FeatureEncoder` همیشه روی یک وضعیت ایستا پس از اعمال حرکت قانونی (یا پیش از ریختن تاس) از دید `Self` فراخوانی می‌شود؛ بنابراین ویژگی `dice` و ثابت `1.0` در بردار وجود ندارند.

### ۲.۲. جدول کامل `216` ویژگی (`feature_schema_version = "fe-216-v1"`, اندیس `0..216`)
- `0..96` (`96`): `self_points[1..=24][0..4]` — `[c>=1, c>=2, c>=3, max(0, c-3)/2.0]` (دامنه `[0.0, 6.0]`).
- `96..192` (`96`): `opp_points[1..=24][0..4]` — همان ۴ نورون برای مهره‌های `Opp` در خانه‌های `Self`-relative.
- `192..196` (`4`): `bar_self / 2.0`, `bar_opp / 2.0`, `off_self / 15.0`, `off_opp / 15.0`.
- `196..200` (`4`): `clamp(pip_self / 375.0, 0, 1)`, `clamp(pip_opp / 375.0, 0, 1)`, `clamp((pip_opp - pip_self)/200.0, -1, 1)`, `is_race_flag`.
- `200..216` (`16` ویژگی به ترتیب دقیق):
  - `200`: `blots_self / 15.0`، `201`: `blots_opp / 15.0`
  - `202`: **`raw_single_die_hit_opportunities_against_self / 36.0`**
  - `203`: **`raw_single_die_hit_opportunities_against_opp / 36.0`**
  - `204`: `longest_prime_self / 6.0` (`min(6, len)/6.0`)، `205`: `longest_prime_opp / 6.0`
  - `206`: `home_pts_self / 6.0`، `207`: `home_pts_opp / 6.0`
  - `208`: `anchors_self / 6.0`، `209`: `anchors_opp / 6.0`
  - `210`: `can_bear_off_self`، `211`: `can_bear_off_opp`
  - `212`: `opp_home_checkers_self / 15.0`، `213`: `opp_home_checkers_opp / 15.0`
  - `214`: `made_pts_self / 7.0`، `215`: `made_pts_opp / 7.0`

**جمع کل دقیق:** `96 + 96 + 4 + 4 + 16 = 216` بُعد (`D_checker = 216`).

### ۲.۳. تعریف صریح `raw_single_die_hit_opportunities` (اندیس‌های ۲۰۲ و ۲۰۳)
- **ماهیت:** این ویژگی **فقط یک شاخص هندسی تقریبی** است و به‌هیچ‌وجه احتمال دقیق ضربه قانونی در یک نوبت کامل یا جایگزینی برای `generate_legal_moves` نیست.
- **نحوه محاسبه:** تعداد جفت‌تاس‌های مرتب `(d1, d2) ∈ {1..6}²` از ۳۶ حالت که در آن حریف یک گام تک‌تاسه `d1` یا `d2` به سمت Blot دارد (در صورت وجود مهره روی Bar، فقط گام تک‌تاسه از Bar بررسی می‌شود).
- **محدودیت‌های صریح:** توالی کامل حرکات قانونی ۲تاسه (مانند ورود از Bar با تاس اول و زدن با تاس دوم)، ضربه‌های غیرمستقیم ۲تاسه (مثلاً فاصله ۷ پیپ)، و قانون اجبار استفاده از تاس بزرگ‌تر در این شاخص لحاظ نمی‌شوند.

---

## ۳. قرارداد `TD(λ)` و تبدیل دقیق دید بازیکن

### ۳.۱. عملگر جابه‌جایی دید ۶کلاسه (`flip_6class_perspective`)
$$\mathbf{q} = (q_{\text{W1}}, q_{\text{WG}}, q_{\text{WBG}}, q_{\text{L1}}, q_{\text{LG}}, q_{\text{LBG}}), \qquad \mathcal{F}(\mathbf{q}) = (q_{\text{L1}},\; q_{\text{LG}},\; q_{\text{LBG}},\; q_{\text{W1}},\; q_{\text{WG}},\; q_{\text{WBG}})$$

### ۳.۲. فرمول `TD(λ)` با مرجع ثابت `turn(s_t)`
در محاسبه هدف آموزشی برای نمونه گام $t$، بازیکن مرجع $P_{\text{ref}} = \text{turn}(s_t)$ ثابت می‌ماند و خروجی شبکه در $s_{t+k}$ با دید $P_{\text{ref}}$ هم‌تراز می‌شود:
$$\mathbf{q}^{(t)}(s_{t+k}) = \begin{cases} \mathbf{q}_{\text{net}}(s_{t+k}) & \text{if } \text{turn}(s_{t+k}) = \text{turn}(s_t) \\ \mathcal{F}(\mathbf{q}_{\text{net}}(s_{t+k})) & \text{if } \text{turn}(s_{t+k}) \ne \text{turn}(s_t) \end{cases}$$
$$\mathbf{y}_t^{\text{TD}} = (1 - \lambda)\sum_{k=1}^{T-t-1} \lambda^{k-1}\,\mathbf{q}^{(t)}(s_{t+k}) + \lambda^{T-t-1}\,\mathbf{e}_{\text{outcome}}^{(t)}$$

*(مثال عددی ۳-انتقالی با `λ=0.5`: در $t+1$ با نوبت سیاه $\mathcal{F}$ اعمال شده و `0.30..0.55` به `0.55..0.30` تبدیل می‌شود؛ در $t+2$ با نوبت سفید بدون تغییر می‌ماند؛ و ترکیب با برد عادی سفید `0.50(0.55) + 0.25(0.70) + 0.25(1.00) = 0.700` برای مولفه `W1` به‌دست می‌آید.)*

---

## ۴. یکسان‌سازی قرارداد Ply و عمق تولید داده نسل ۰

- **`lookahead_rolls` ($L \in \{0, 1, 2, 3, 4\}$):** تعداد لایه‌های کامل رول تاس آینده (`Chance Nodes`):
  - $L = 0$ (**ارزیابی ایستا**): بدون نگاه به رول‌های آینده (در GNUbg معادل `0-ply` و در XG معادل `1-ply`).
  - $L = 1$: ۱ رول نگاه به جلو؛ $L = 2$: ۲ رول نگاه به جلو.
- **نسل ۰:** `Heuristic Playout Policy` + `lookahead_rolls = 0` (ارزیابی ایستا). عدد `50,000` بازی صرفاً یک فرض اولیه تجربی است.
- **متادیتای اجباری هر نمونه:** `game_id`, `position_id`, `player_perspective`, `generator_policy_version`, `model_version`, `label_contract_version ("lc-6class-v1")`, `seed`, `sample_count`, `uncertainty_ci_half`, `label_source` (`GameOutcome` | `TD_Lambda` | `Rollout_Stat`).

---

## ۵. وضعیت `CubeDecisionModule` و Janowski (خارج از محدوده Phase 4A — نیازمند طراحی مجزا پیش از 4C)

> [!IMPORTANT]
> **وضعیت فعلی بخش Cube:** ماژول `CubeDecisionModule` خارج از محدوده Phase 4A است. بخش **Match Play (ترکیب ۶ پیامد با `MET`)** دارای قرارداد کامل است، اما **مدل Janowski در Money Game (`E_live`، آستانه‌های `DP` و `TG` و پارامتر $\lambda$) هنوز به قرارداد آماده پیادهسازی نرسیده است و صریحاً نیازمند طراحی تکمیلی پیش از شروع Phase 4C اعلام می‌شود.**

1. **قرارداد واحد Equity در Money Game (قانون استاندارد تختهنرد):**
   - واحد Equity برابر **ارزش مکعب جاری $C$** است.
   - اگر `Self` مکعب $C$ را به $2C$ دوبل کند و `Opp` **Pass** بدهد، بازی پیش از دو برابر شدن مکعب به پایان می‌رسد و `Self` مقدار **$1 \times C$** دریافت می‌کند؛ بنابراین در واحد مکعب جاری $C$، ارزش `Double/Pass` برابر **`+1.0`** است (و در صورت **Take**، ارزش بازی به $2C$ افزایش می‌یابد و در واحد $C$ برابر `2.0 * E_cubeful_at_2C` است).
2. **Match Play (`MET`):** ترکیب ۶ پیامد با جدول `MET` (مطابق فرمول $\text{MWC}_{\text{ND}}, \text{MWC}_{\text{DT}}, \text{MWC}_{\text{DP}} = \text{MET}(a - C, b)$) با انتشار خطای `Unavailable` در امتیازهای خارج از محدوده.

---

## ۶. `FullStateKey`، قرارداد `.bgmodel` و معیار آماری Pruning

1. **`FullStateKey`:** شامل تمام فیلدهای مؤثر (`BoardKey, turn, dice, mode, target_score, score[0..2], cube.value, cube.owner, cube.offered_by, is_crawford, crawford_used, jacoby, beaver, phase`). در `Transposition Table`، علاوه بر هش ۶۴ بیتی، کلید کامل ذخیره و برای حذف Hash Collision مقایسه می‌شود.
2. **قالب `.bgmodel`:** تک‌قالب باینری Little-Endian (`magic = "BGMODEL1"`, `sha256_payload` روی `[header_len || header_json || tensor_bytes]`, `header_len`, `header_json` شامل `feature_schema_version = "fe-216-v1"`, `layer_spec`, `temperature`, و `tensor_bytes`). Loader مستقل از پهنای لایه است و `input_dim == 216, output_dim == 6` را بررسی می‌کند. در نبود مدل معتبر، `is_ready = false`.
3. **معیار Pruning (`3-ply+` در Phase 4C):** مقایسه **زوجی (Paired)** روی `N = 1,500` موقعیت در هر رژیم (`Race`, `Contact`, `Backgame`) با **کران پایین Wilson Score 95% CI $\ge 99.5\%$** (حداکثر ۲ اختلاف از ۱۵۰۰ موقعیت).
4. **VR:** تا زمان اثبات کالیبراسیون و آزمایش کنترل‌شده در Phase 4C غیرفعال است.
