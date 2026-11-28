# سند طراحی Phase 4 (نسخه بازبینی‌شده — Revision 3)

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

### ۱.۳. طبقه‌بند Backgame (Heuristic Regime Classifier نسخه ۱ — Hard Routing)
> **تصریح:** در نسخه ۱، مسیریابی به‌صورت **طبقه بندی سخت (Hard Routing)** انجام می‌شود (`Race` $\rightarrow$ `Backgame` $\rightarrow$ `Contact`). قاعده زیر یک **Heuristic Regime Classifier نسخه اول** است، نه تعریف جهانشمول Backgame.

- **تعریف دقیق `swap_colors(board)` روی نمایش Canonical:**
  - برای هر `i in 0..24`: `swapped.points[i] = -board.points[23 - i]` (آینه‌کردن اندیس‌ها + معکوس‌کردن علامت مهره‌ها).
  - `swapped.bar = [board.bar[1], board.bar[0]]` و `swapped.off = [board.off[1], board.off[0]]`.
  - با این تبدیل، `classify(board) == classify(swap_colors(board))` به‌صورت کامل برقرار است.

اگر `is_race == false` باشد، برای هر بازیکن $P \in \{\text{White}, \text{Black}\}$:
- `anchors(P)` = تعداد `pt in 19..=24` (نسبی $P$) با `relative_at(P, pt) >= 2`.
- `deep_checkers(P)` = `bar[P] + sum_{pt=13..=24} max(0, relative_at(P, pt))`.
- `pip_deficit(P)` = `pip_count(P) as i32 - pip_count(P.opponent()) as i32`.
- **شرط اصلاح‌شده Heuristic Backgame:** برای حداقل یکی از دو طرف:
  `((anchors(P) >= 2 && deep_checkers(P) >= 4 && pip_deficit(P) >= 20) || (anchors(P) >= 1 && deep_checkers(P) >= 4 && pip_deficit(P) >= 35))`
  *(بنابراین وجود ۲ لنگر به‌تنهایی بدون عقب‌ماندگی `pip_deficit >= 20` هرگز به شبکه Backgame هدایت نمی‌شود و به `Contact` می‌رود.)*

### ۱.۴. سناریوهای تست قابل بازتولید (همگی با مجموع دقیق ۱۵ مهره سفید و ۱۵ مهره سیاه)
*(در تمام آرایه‌های زیر، اندیس‌های ذکرنشده برابر `0` هستند و `bar=[0,0], off=[0,0]` مگر خلاف آن ذکر شود.)*
1. **شروع استاندارد:** `Board::standard()` $\rightarrow$ `Contact`.
2. **Race قطعی:** `points[5]=15, points[18]=-15` (هر طرف ۱۵، `pip_w=90, pip_b=90`) $\rightarrow$ `Race`.
3. **آخرین موقعیت Contact:** `points[7]=1, points[0]=14, points[6]=-1, points[23]=-14` $\rightarrow$ `Contact`.
4. **مرزی یک‌طرفه:** `points[7]=1, points[0]=14, points[6]=-2, points[23]=-13` $\rightarrow$ `Contact`.
5. **مهره روی Bar:** `bar=[1,0], points[0]=14, points[23]=-15` $\rightarrow$ `Contact`.
6. **تست منفی — Holding ۱-لنگری:** `points[19]=2, points[5]=13, points[18]=-15` (`anchors_w=1, deep_checkers_w=2 < 4`) $\rightarrow$ `Contact`.
7. **تست منفی — ۲ لنگر در خانه حریف اما بدون عقب‌ماندگی کافی (`pip_deficit < 20`):**
   `points[23]=2, points[21]=2, points[0]=11` (`pip_w=48+44+11=103`),
   `points[0]` پر است پس سیاه در `points[18]=-15` (`pip_b=90`, `pip_deficit_w = 13 < 20`) $\rightarrow$ **`Contact`** (نه `Backgame`).
8. **تست منفی — Prime-vs-Prime با ۲ لنگر خارج از خانه حریف:**
   `points[17]=2, points[15]=2, points[5]=3, points[4]=3, points[3]=5` (`anchors_w=0` در `19..=24`),
   `points[6]=-2, points[8]=-2, points[18]=-11` $\rightarrow$ `Contact`.
9. **تست مثبت — Backgame واقعی ۲-لنگری:**
   `points[23]=2, points[21]=2, points[12]=5, points[5]=6` (`pip_w=48+44+65+36=193`),
   `points[0]=-2, points[18]=-13` (`pip_b=2+78=80`, `pip_deficit_w=113 >= 20`) $\rightarrow$ `Backgame`.
10. **تست تقارن:** برای تمام موارد ۱ تا ۹، `classify(swap_colors(B)) == classify(B)`.

---

## ۲. قرارداد `FeatureEncoder` (دقیقاً `D_checker = 222` بُعد `f32`)

### ۲.۱. زمان فراخوانی Encoder و حذف ویژگی‌های زائد
- `FeatureEncoder` **همیشه روی یک وضعیت ایستا پس از اعمال حرکت قانونی (یا وضعیت پیش از تاس)** از دید بازیکنی که نوبت بعدی اوست (`Self`) فراخوانی می‌شود؛ یعنی **تاس بعدی هنوز ریخته نشده است**.
- ویژگی‌های `dice` و ثابت `1.0` در بردار ورودی وجود ندارند.

### ۲.۲. جدول کامل `222` ویژگی (اندیس `0..222`)
- `0..96`: `self_points[1..=24][0..4]` — `[c>=1, c>=2, c>=3, max(0, c-3)/2.0]` (دامنه `[0.0, 6.0]`).
- `96..192`: `opp_points[1..=24][0..4]` — همان ۴ نورون برای مهره‌های `Opp` در خانه‌های `Self`-relative.
- `192..196`: `bar_self / 2.0`, `bar_opp / 2.0`, `off_self / 15.0`, `off_opp / 15.0`.
- `196..200`: `clamp(pip_self / 375.0, 0, 1)`, `clamp(pip_opp / 375.0, 0, 1)`, `clamp((pip_opp - pip_self)/200.0, -1, 1)`, `is_race_flag`.
- `200..216` (به ترتیب دقیق):
  - `200`: `blots_self / 15.0`، `201`: `blots_opp / 15.0`
  - `202`: **`unblocked_single_die_shots_against_self / 36.0`**
  - `203`: **`unblocked_single_die_shots_against_opp / 36.0`**
  - `204`: `longest_prime_self / 6.0` (`min(6, len)/6.0`)، `205`: `longest_prime_opp / 6.0`
  - `206`: `home_pts_self / 6.0`، `207`: `home_pts_opp / 6.0`
  - `208`: `anchors_self / 6.0`، `209`: `anchors_opp / 6.0`
  - `210`: `can_bear_off_self`، `211`: `can_bear_off_opp`
  - `212`: `opp_home_checkers_self / 15.0`، `213`: `opp_home_checkers_opp / 15.0`
  - `214`: `made_pts_self / 7.0`، `215`: `made_pts_opp / 7.0`
- `216..222`: `cube_log2_norm`, `cube_owned_self`, `cube_owned_opp`, `is_match_play`, `is_crawford`, `jacoby_active`.

### ۲.۳. تعریف دقیق `unblocked_single_die_shots` (اندیس‌های ۲۰۲ و ۲۰۳) و مثال‌های مرزی
- **تعریف صریح:** این ویژگی **فقط تعداد جفت‌تاس‌های مرتب `(d1, d2) ∈ {1..6}²` از ۳۶ حالت را می‌شمارد که در آن حریف حداقل یک گام تک‌تاسه `d1` یا `d2` برای زدن مستقیم یک Blot دارد** (با رعایت ورود اجباری از Bar: اگر `bar[Opp] > 0` باشد، فقط ورود از Bar با تاس `25 - opp_blot` بررسی می‌شود و مهره‌های روی تخته حریف نادیده گرفته می‌شوند).
- **محدودیت صریح:** این ویژگی به عمد برای سرعت $O(1)$ در درخت جستجو، **حرکت قانونی کامل ۲تاسه (`generate_legal_moves`)** را اجرا نمی‌کند؛ بنابراین:
  1. **مثال مرزی ۱ (ورود از Bar):** اگر `bar[Opp] >= 1` باشد و `Self` روی خانه ۱۵ `Opp` یک Blot داشته باشد، شمارش = `0` (چون `Opp` ابتدا باید از Bar به `19..=24` وارد شود).
  2. **مثال مرزی ۲ (ضربه ۲تاسه غیرمستقیم):** اگر مهره `Self` در فاصله ۷ پیپ از مهره `Opp` باشد (`6+1` یا `5+2`)، در `unblocked_single_die_shots` شمارش نمی‌شود (زیرا نیاز به ۲ گام دارد).
  3. **مثال مرزی ۳ (قانون تاس بزرگ‌تر):** اگر `Opp` بتواند با تاس `3` بزند ولی به دلیل قانون اجبار استفاده از تاس بزرگ‌تر `5` در نوبت واقعی مجاز به بازی `3` نباشد، این ویژگی همچنان `3` را به‌عنوان یک Single-Die Shot خام می‌شمارد.

---

## ۳. قرارداد `TD(λ)` و تبدیل دقیق دید بازیکن

### ۳.۱. عملگر جابه‌جایی دید ۶کلاسه (`flip_6class_perspective`)
خروجی شبکه همواره از دید بازیکن نوبت‌دار (`Self`) است:
$$\mathbf{q} = (q_{\text{W1}}, q_{\text{WG}}, q_{\text{WBG}}, q_{\text{L1}}, q_{\text{LG}}, q_{\text{LBG}})$$
تبدیل دقیق به دید بازیکن مقابل (`Opp`):
$$\mathcal{F}(\mathbf{q}) = (q_{\text{L1}},\; q_{\text{LG}},\; q_{\text{LBG}},\; q_{\text{W1}},\; q_{\text{WG}},\; q_{\text{WBG}})$$

### ۳.۲. فرمول `TD(λ)` با مرجع ثابت `turn(s_t)`
در محاسبه هدف آموزشی برای نمونه گام $t$، **بازیکن مرجع $P_{\text{ref}} = \text{turn}(s_t)$ ثابت می‌ماند**، اما شبکه در گام‌های بعدی $s_{t+k}$ از دید بازیکن نوبت‌دار همان گام ($\text{turn}(s_{t+k})$) استنتاج می‌کند. بنابراین پیش از ترکیب، بردار خروجی شبکه با دید $P_{\text{ref}}$ هم‌تراز می‌شود:

$$\mathbf{q}^{(t)}(s_{t+k}) = \begin{cases} \mathbf{q}_{\text{net}}(s_{t+k}) & \text{if } \text{turn}(s_{t+k}) = \text{turn}(s_t) \\ \mathcal{F}(\mathbf{q}_{\text{net}}(s_{t+k})) & \text{if } \text{turn}(s_{t+k}) \ne \text{turn}(s_t) \end{cases}$$

$$\mathbf{y}_t^{\text{TD}} = (1 - \lambda)\sum_{k=1}^{T-t-1} \lambda^{k-1}\,\mathbf{q}^{(t)}(s_{t+k}) + \lambda^{T-t-1}\,\mathbf{e}_{\text{outcome}}^{(t)}$$

### ۳.۳. مثال عددی ۳-انتقالی (`λ = 0.5`, بازی در $T = t+3$ با برد عادی سفید تمام می‌شود)
فرض: در $s_t$ نوبت **سفید** است ($\mathbf{e}_{\text{outcome}}^{(t)} = (1, 0, 0, 0, 0, 0)$).
- گام $t+1$ (نوبت **سیاه** $\ne$ سفید): شبکه از دید سیاه خروجی $\mathbf{q}_{\text{net}}(s_{t+1}) = (0.30, 0.05, 0.00, 0.55, 0.10, 0.00)$ می‌دهد. تبدیل به دید سفید:
  $$\mathbf{q}^{(t)}(s_{t+1}) = \mathcal{F}(\mathbf{q}_{\text{net}}(s_{t+1})) = (0.55, 0.10, 0.00, 0.30, 0.05, 0.00)$$
- گام $t+2$ (نوبت **سفید** $=$ سفید): شبکه از دید سفید خروجی $\mathbf{q}_{\text{net}}(s_{t+2}) = (0.70, 0.15, 0.00, 0.12, 0.03, 0.00)$ می‌دهد. بدون تغییر:
  $$\mathbf{q}^{(t)}(s_{t+2}) = (0.70, 0.15, 0.00, 0.12, 0.03, 0.00)$$
- هدف نهایی $\mathbf{y}_t^{\text{TD}}$ با $\lambda = 0.5$:
  - وزن $t+1$: $(1 - 0.5) \cdot 0.5^0 = 0.50$
  - وزن $t+2$: $(1 - 0.5) \cdot 0.5^1 = 0.25$
  - وزن ترمینال $t+3$: $0.5^2 = 0.25$
  - جمع مولفه اول ($W1$): $0.50(0.55) + 0.25(0.70) + 0.25(1.00) = 0.275 + 0.175 + 0.250 = \mathbf{0.700}$ (جمع کل ۶ مولفه دقیقاً `1.000`).

---

## ۴. یکسان‌سازی قرارداد Ply و عمق تولید داده نسل ۰

برای حذف کامل دوگانگی، در تمام کدها و اسناد این پروژه **تنها یک معیار عملیاتی واحد** وجود دارد:
- **`lookahead_rolls` ($L \in \{0, 1, 2, 3, 4\}$):** تعداد لایه‌های کامل رول تاس آینده (`Chance Nodes`) که پس از حرکات قانونی تاس فعلی گسترش داده می‌شوند:
  - $L = 0$ (**ارزیابی ایستا / Static Evaluation**): بدون گسترش رول‌های آینده. *(مقایسه تاریخی: در GNUbg با عنوان `0-ply` و در XG با عنوان `1-ply` نمایش داده می‌شود.)*
  - $L = 1$ (**۱ رول نگاه به جلو**): گسترش ۲۱ تاس حریف. *(در GNUbg `1-ply`، در XG `2-ply`.)*
  - $L = 2$ (**۲ رول نگاه به جلو**): گسترش ۲۱×۲۱ رول. *(در GNUbg `2-ply`، در XG `3-ply`.)*
- **تولید داده نسل ۰:** از **`Heuristic Playout Policy` + `lookahead_rolls = 0` (ارزیابی ایستا، بدون نگاه به جلو)** استفاده می‌کند. تعداد `50,000` بازی صرفاً یک فرض اولیه است.
- **تفاوت برچسب‌ها و متادیتای اجباری:** `GameOutcome` (One-Hot تک‌بازی)، `TD_Lambda` (بازده ترکیبی بوت‌استرپ)، `Rollout_Stat` (میانگین $N$ رول‌اوت با `uncertainty_ci_half`). متادیتای هر نمونه: `game_id`, `position_id` (`FullStateKey` hash), `player_perspective`, `generator_policy_version`, `model_version`, `label_contract_version ("lc-6class-v1")`, `seed`, `sample_count`, `uncertainty_ci_half`, `label_source`.

---

## ۵. فرمول Janowski و تست‌های عددی `CubeDecisionModule`

### ۵.۱. فرمول Janowski در Money Game (بر حسب واحد مکعب جاری $C$)
با احتمال برد $p_0 > 0$ و $p_0 < 1$:
- میانگین ارزش برد Cubeless: $W = 1 + \frac{p_1}{p_0} + \frac{p_2}{p_0}$
- میانگین ارزش باخت Cubeless: $L = 1 + \frac{p_3}{1 - p_0} + \frac{p_4}{1 - p_0}$
- نقطه Take با کارایی مکعب $x \in [0, 1]$ (معروف به $\lambda$):
  $$\text{TP}(x) = \frac{L - 0.5}{W + L + 0.5x}$$
  *(در حالت بدون گمن $W=1, L=1$: برای Dead Cube با $x=0 \implies \text{TP}=0.25$ و برای Live Cube با $x=1 \implies \text{TP}=0.20$.)*
- تخمین Equity با مکعب زنده: $E_{\text{cubeful}} = (1 - x) E_{\text{dead}} + x E_{\text{live}}(p, x)$ که $E_{\text{live}}$ از درونیابی خطی تکه‌ای Janowski بین آستانه‌های $(0, \text{TP}(x), \text{DP}(x), \text{TG}(x), 1)$ بر حسب مالکیت مکعب (`Center`, `Self`, `Opp`) به‌دست می‌آید.
- **تصمیم باز (Unresolved):** مقادیر دقیق $x$ ($\lambda$) برای رژیم‌های `Contact/Race/Backgame` و کالیبراسیون حالات چندگمنی پیچیده، **تا Phase 4C به‌عنوان فرض حل‌نشده** باقی می‌ماند و در Phase 4A پیاده‌سازی نمی‌شود.

### ۵.۲. تست‌های عددی الزامی `CubeDecisionModule` (در Phase 4C)
1. **Money Game غیر-Jacoby (`cube=1`, بدون گمن, $p_0=0.25$):** Dead-cube Take Point دقیقاً `0.25` ($E_{\text{dead}} = -0.500$) و با Double به `2` در واحد مکعب جاری $E_{\text{double/pass}} = +1.0$.
2. **Money Game با Jacoby (`cube=1`, `p0=0.60, p1=0.30`):** $E_{\text{cubeless, jacoby\_c1}} = 2(0.60) - 1 = +0.200$ (گمن‌ها ۱ امتیاز شمرده می‌شوند، نه ۰).
3. **Match Play (`3-3` با `C=1`, برد عادی/گمن/بک‌گمن):** $\text{MWC}_{\text{DP}} = \text{MET}(2,3) = 0.598$.
4. **Post-Crawford (`1-2`, `is_post_crawford=true`):** $\text{MWC}(1,2) = 0.750$؛ در صورت `MET Unavailable` (`>25-away`)، خطای `Unavailable` برگردانده می‌شود.

---

## ۶. `FullStateKey`، قرارداد `.bgmodel` و معیار آماری Pruning

1. **`FullStateKey`:** شامل تمام فیلدهای مؤثر:
   `(BoardKey, turn, dice, mode, target_score, score[0], score[1], cube.value, cube.owner, cube.offered_by, is_crawford, crawford_used, jacoby, beaver, phase)`.
   در `Transposition Table`، علاوه بر هش ۶۴ بیتی `(FullStateKey, remaining_lookahead_rolls)`، **کلید کامل `FullStateKey` ذخیره و پیش از استفاده مقایسه می‌شود** تا Hash Collision هرگز رخ ندهد.
2. **قالب `.bgmodel`:** تک‌قالب باینری Little-Endian (`magic = "BGMODEL1"`, `sha256_payload` روی `[header_len || header_json || tensor_bytes]`, `header_len`, `header_json` شامل `feature_schema_version = "fe-222-v1"`, `layer_spec`, `temperature`, و `tensor_bytes`). Loader مستقل از پهنای لایه است؛ در نبود مدل معتبر، `is_ready = false`.
3. **اصلاح معیار آماری Pruning (`3-ply+`):**
   - **روش:** مقایسه **زوجی (Paired)** روی موقعیت‌های یکسان (`Pruned` vs `Unpruned` در همان `lookahead_rolls`) به تفکیک ۳ رژیم (`Race`, `Contact`, `Backgame`).
   - **حجم نمونه و فاصله اطمینان Wilson 95%:** برای هر رژیم **`N = 1,500` موقعیت** از مجموعه Validation (مجموعاً `4,500` موقعیت). با **۰ خطا** در `1,500` موقعیت، کران پایین **Wilson Score 95% CI** برابر `99.74% >= 99.5%` است؛ با حداکثر `<= 2` اختلاف در `1,500` موقعیت، کران پایین $\ge 99.5\%$ (و در `N = 1,000` با $\le 1$ اختلاف، کران پایین `99.44%`). بنابراین **هدف پذیرش:** `N = 1,500` در هر رژیم با **Wilson 95% Lower Bound >= 99.5%** (یعنی حداکثر ۲ اختلاف از ۱۵۰۰ موقعیت).
   - **VR:** تا زمان اثبات کالیبراسیون و آزمایش کنترل‌شده کاهش واریانس در Phase 4C غیرفعال است.
