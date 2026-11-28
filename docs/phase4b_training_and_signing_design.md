# سند طراحی Phase 4B (نسخه بازبینی‌شده — Revision 1)

> **وضعیت:** سند طراحی پیش از کدنویسی. هیچ کد اجرایی، تست، اسکریپت آموزشی، دیتاست یا فایل مدلی ایجاد نشده است؛ Phase 4B.1 هنوز مجوز اجرا ندارد و قفل امنیتی Phase 4A.2 (`is_ready = false`) دست‌نخورده است.

---

## ۱. نمودار جریان داده (End-to-End Pipeline)

```mermaid
flowchart TB
    Gen["1. تولید موقعیت (Self-Play + Synthetic Race + Seeded Backgame)"] --> Valid["2. اعتبارسنجی قانونی + برچسب منشأ (origin_kind)"]
    Valid --> Dedup["3. جداسازی GameGroupId + کنترل BoardKeyCanonical و CheckerStateKey"]
    Dedup --> Teacher["4. برچسب‌گذاری Teacher (gnubg -t -q @ 2-ply Cubeless)"]
    Teacher --> LCheck["5. تبدیل ریاضی به target_q6 و اعتبارسنجی (Sum=1 ± 0.003)"]
    LCheck --> Pilot["6. ارزیابی Pilot (5,000 per regime) و برآورد واقعی منابع"]
    Pilot --> Train["7. آموزش PyTorch (3 مدل) + کالیبراسیون Temperature"]
    Train --> Eval["8. ارزیابی آماری (Log Loss, Brier, ECE, MAED + 95% CI vs Baseline)"]
    Eval --> Sign["9. امضای باینری متعارف Ed25519 (خارج از Git) -> .bgmodel"]
    Sign --> Verify["10. تأیید Keyring در Rust Loader -> is_ready = true (فاز 4B.3)"]
```

---

## ۲. قرارداد امضای دیجیتال `Ed25519` و سریالایزیشن باینری متعارف

### ۲.۱. پیام متعارف باینری مستقل از زبان (`BGMODEL1-SIG-V1`)
برای حذف کامل ابهام‌های JSON (ترتیب کلیدها، `null`، فاصله‌ها، نمایش `f32` و Enumها) بین Python و Rust، پیام امضا به‌صورت یک بایت‌رشته باینری **Little-Endian** قطعی ساخته می‌شود (`str` با `u32 LE len` + UTF-8 بدون BOM):

1. `prefix`: `"BGMODEL1-SIG-V1"` (`15 bytes` ASCII)
2. `key_id`: `u32 len + UTF-8` (مثلاً `"emirmo69-op-2026-v1"`)
3. `format_version`: `u32 len + UTF-8` (`"1.0"`)
4. `model_version`: `u32 len + UTF-8`
5. `feature_schema_version`: `u32 len + UTF-8` (`"fe-216-v1"`)
6. `regime_id`: `u8` (`0 = Race`, `1 = Backgame`, `2 = Contact`)
7. `layer_count`: `u32 LE`، و برای هر لایه: `(in_dim: u32 LE, out_dim: u32 LE, activation: u8 {0=Linear, 1=ReLU, 2=SiLU})`
8. `temperature_bits`: `u32 LE` (`f32::to_bits()`)
9. `training_run_id`: `u32 len + UTF-8`
10. `dataset_id`: `u32 len + UTF-8`
11. `dataset_sha256`: `32 bytes` (هش فایل Manifest دیتاست آموزش)
12. `training_games`: `u64 LE`
13. `validation_ece_bits`: `u64 LE` (`f64::to_bits()`)
14. `eval_report_sha256`: `32 bytes` (هش گزارش ارزیابی JSON)
15. `actual_weight_l2_bits`: `u32 LE` (`f32::to_bits()`)
16. `tensor_sha256`: `32 bytes` (`SHA-256(tensor_bytes)`)

- **فرآیند امضا:** $\mathbf{d} = \text{SHA-256}(\text{canonical\_bytes})$؛ امضای ۶۴ بایتی `Ed25519` روی $\mathbf{d}$ تولید و به‌صورت ۱۲۸ کاراکتر Hex در `provenance.signature_hex` ذخیره می‌شود.
- **بردار آزمایشی ثابت (Cross-Language Test Vector برای 4B.3):**
  - با ورودی ثابت `key_id="k1"`, `format_version="1.0"`, `model_version="m1"`, `feature_schema_version="fe-216-v1"`, `regime_id=2`, `layers=[(216,6,0)]`, `temperature=1.0 (0x3f800000)`, `training_run_id="r1"`, `dataset_id="d1"`, `dataset_sha256=[0x00;32]`, `training_games=1`, `validation_ece=0.01 (0x3f847ae147ae147b)`, `eval_report_sha256=[0x00;32]`, `actual_weight_l2=1.0 (0x3f800000)`, `tensor_sha256=[0x00;32]`:
  - پیشوند بایتی آغازین (۲۴ بایت اول): `42474d4f44454c312d5349472d5631` + `02000000 6b31` + `03000000 312e30`؛ تطابق دقیق ۱۰۰٪ `SHA-256` این بایت‌رشته در Python و Rust در تست‌های 4B.3 اجباری است.

### ۲.۲. مدیریت کلید، چرخش (`Rotation`) و ابطال (`Revocation`)
- **نگهداری کلید خصوصی:** کلید خصوصی `Ed25519` **مطلقاً خارج از مخزن Git و خارج از محیط عمومی CI** نگهداری می‌شود.
- **Trusted Keyring در Rust:** آرایه‌ای از `(key_id, public_key_32B, is_revoked)` در کلاینت تعریف می‌شود تا امکان چرخش کلید جدید و ابطال کلیدهای قدیمی/لو رفته (`is_revoked = true`) بدون شکستن ساختار وجود داشته باشد. تا زمان پیادهسازی و تأیید رمزنگاری در 4B.3، `is_ready = false` باقی می‌ماند.

---

## ۳. قرارداد برچسب‌گذاری Teacher (`GNU Backgammon`)

### ۳.۱. دستور اجرایی دقیق و تنظیمات
فراخوانی فرآیند خارجی `gnubg -t -q` با دستورات زیر (همواره در حالت **Cubeless** و عمق **`GnuBG 2-ply` = `lookahead_rolls = 2`**):
```text
set confirm new off
set evaluation chequerplay evaluation cubeful off
set evaluation chequerplay evaluation plies 2
set xgid <XGID>
eval
```
- **پرسپکتیو:** `XGID` نوبت بازیکن فعال (`turn = 1` یا `-1`) را تنظیم می‌کند و خروجی `eval` همواره از دید **Player-on-Roll (`Self`)** است.
- **ثبت تنظیمات Teacher:** نسخه دقیق `gnubg` (مثلاً `1.08.003`)، وضعیت `bearoff_db` (`6-point exact` پیش‌فرض GnuBG)، `cubeful = off` و `plies = 2` در متادیتای دیتاست ثبت می‌شوند.

### ۳.۲. نمونه واقعی خروجی خام و فرمول تبدیل به `target_q6`
خروجی `gnubg eval` شش احتمال `(Win, Wg, Wbg, Lose, Lg, Lbg)` را می‌دهد که در آن `Win = p0`, `Wg = p1` (گمن یا بک‌گمن), `Wbg = p2`, `Lose = 1 - p0`, `Lg = p3`, `Lbg = p4` هستند. تبدیل دقیق به ۶ کلاس مجزا و ناسازگار:
- `q_W1  = Win - Wg`
- `q_WG  = Wg - Wbg`
- `q_WBG = Wbg`
- `q_L1  = Lose - Lg`
- `q_LG  = Lg - Lbg`
- `q_LBG = Lbg`

**نمونه خام:**
`0.542  0.142  0.008 - 0.458  0.113  0.008`
$\implies$ `target_q6 = [0.400, 0.134, 0.008, 0.345, 0.105, 0.008]` (جمع دقیق = `1.000`).
**اعتبارسنجی:** تمام مقادیر در `[-0.002, 1.002]` و $|\sum q_i - 1.0| \le 0.003$ بررسی و در صورت نقض رد می‌شوند.

### ۳.۳. مرز حقوقی GPLv3
- هیچ کد منبع، باینری یا فایل `.weights` پروژه `GNU Backgammon` کپی یا وارد محصول نمی‌شود.
- نسخه و مجوز `GNU Backgammon (GPLv3)` در دیتاست ثبت می‌گردد و **وضعیت حقوقی بازتوزیع دیتاست و مدل‌های حاصل پیش از انتشار عمومی/تجاری محصول به‌طور مستقل بررسی و تعیین خواهد شد**.

---

## ۴. جلوگیری از نشت داده (`Data Leakage`) با ۳ کلید مجزا

1. **`BoardKeyCanonical`:** `min(XGID_board(B), XGID_board(swap_colors(B)))` — تشخیص یکسانی هندسی تخته مستقل از رنگ و پرسپکتیو.
2. **`CheckerStateKey`:** `(XGID_board(B), turn)` — تشخیص ورودی دقیق `FeatureEncoder (fe-216-v1)`.
3. **`GameGroupId`:** شناسه یکتای دست بازی (`game_id`) — تمام موقعیت‌های یک دست منحصراً در یک Split قرار می‌گیرند.

**پروتکل Split و حذف تکراری:**
- تقسیم `80% Train / 10% Validation / 10% Internal Test` در سطح `GameGroupId`.
- حذف تکراری‌های `CheckerStateKey` **درون هر مجموعه** (Train, Val, Test).
- حذف هر نمونه که `BoardKeyCanonical` آن در بیش از یک مجموعه یا در فایل قفل‌شده **`Blind Benchmark Corpus`** (`benchmarks/blind_corpus_v1.jsonl`) ظاهر شود. `Blind Corpus` در تمام طول آموزش و تنظیم Hyperparameter غیرقابل دسترس می‌ماند.

---

## ۵. تولید دیتاست و تفکیک منشأ موقعیت‌ها

- **روش تولید:**
  - `SelfPlay` (سیاست پایه + تنوع تاس و عمق): منبع اصلی `Contact`، `Race` و `Backgame`های طبیعی.
  - `SyntheticRace` (موقعیت‌های Race قانونی با ۶ تا ۱۵ مهره، غیر پایانی) و `SeededBackgame` (بذرهای قانونی با ۲ لنگر و ادامه Self-Play برای پوشش موقعیت‌های نادر).
- **اعتبارسنجی قانونی:** تمام موقعیت‌ها باید `board.is_valid()`، `!board.is_game_over()` و `classify_board(board)` منطبق با رژیم هدف را پاس کنند.
- **طرح کامل رکورد دیتاست:** `game_id`, `board_key_canonical`, `checker_state_key`, `origin_kind ("SelfPlay" | "SyntheticRace" | "SeededBackgame")`, `generator_policy_version`, `encoder_version ("fe-216-v1")`, `teacher_version`, `teacher_eval_settings`, `seed`, `regime`, `player_perspective`, `target_q6`, `target_cubeless_eq`, `label_contract_version ("lc-6class-v1")`.

---

## ۶. آموزش، معیارهای ارزیابی و حذف `Best-Move Agreement` از Phase 4B

- **تابع Loss و Equity:** $\mathcal{L} = \text{CrossEntropy}(\mathbf{q}_{\text{pred}}, \mathbf{q}_{\text{target}}) + 0.25 \cdot \text{Huber}(E_{\text{pred}}, E_{\text{target}})$ که $E_{\text{pred}}$ مستقیماً از $\mathbf{q}_{\text{pred}}$ محاسبه می‌شود.
- **تغییر معیار پذیرش (حذف Move Ranking از 4B):** به دلیل نبود موتور Search در Phase 4B، معیارهای `Best-Move Agreement` و `Top-2 Agreement` به **Phase 4C/4D** منتقل می‌شوند.
- **معیارهای کمی Phase 4B (به‌تفکیک رژیم، با گزارش `N` و `95% Bootstrap CI`):**
  1. **Multi-class Log Loss** (روی ۶ کلاس مجزا).
  2. **Multi-class Brier Score** (روی ۶ کلاس) + **Binary Win Brier Score**.
  3. **ECE (Expected Calibration Error):** با ۱۵ Bin یکنواخت (یا Adaptive در Binهای با $< 30$ نمونه) به‌طور جداگانه برای `Win`، `Gammon` و `Backgammon`.
  4. **MAED:** میانگین قدرمطلق اختلاف `Cubeless Equity` نسبت به Teacher.
  - **مبنای پذیرش نسبت به Baseline:** هر مدل باید روی `Internal Test` از دو Baseline ساده (**توزیع یکنواخت/پیش‌فرض** و **رگرسیون خطی/Ridge روی ویژگی‌های `fe-216-v1`**) در تمام شاخص‌های Log Loss، Brier و MAED با فاصله اطمینان `95% CI` برتری معنادار داشته باشد و پس از کالیبراسیون Temperature به `ECE <= 0.025` برسد.

---

## ۷. برنامه Pilot مقدماتی (پیش از هرگونه تولید انبوه ۳۰۰ هزارتایی)

پیش از تولید دیتاست اصلی، در مرحله **4B.1** فقط یک **Pilot محدود (`5,000` موقعیت از هر رژیم = `15,000` موقعیت کل)** اجرا می‌شود تا موارد زیر به‌صورت واقعی اندازه‌گیری شوند:
1. سرعت واقعی برچسب‌گذاری `gnubg 2-ply` (`ms / position`) و برآورد زمان کل.
2. نرخ خطا/رد شدن خروجی Teacher (`%`).
3. نرخ حذف نمونه‌ها بر اثر تکراری بودن `BoardKeyCanonical` / `CheckerStateKey`.
4. حجم واقعی فایل خام `JSONL` در برابر `Parquet` فشرده (یادآوری: تنها ذخیره خام ۳۰۰k بردار `216 × f32` معادل ~۲۵۹ مگابایت است).
5. توزیع متغیرهای کلیدی (Pip Count، تعداد مهره و درصد `origin_kind`).

**تولید دیتاست کامل (`300k` یا عدد اصلاح‌شده) تنها پس از بررسی و تأیید گزارش Pilot مجاز خواهد بود.**

---

## ۸. ریسک‌ها و وابستگی‌های اجرایی
- **ریسک زمان Teacher (`gnubg 2-ply`):** کنترل با Pilot 15k تایی و موازی‌سازی فرآیندهای `gnubg`.
- **ریسک توزیع غیراصلی در موقعیت‌های `SeededBackgame`:** تفکیک صریح `origin_kind` و سنجش جداگانه عملکرد روی زیرمجموعه `SelfPlay` خالص.
- **وابستگی‌های خارجی:** Python `PyTorch`، `pyarrow/parquet` و `cryptography` (برای آموزش و امضای آفلاین)، و `ed25519-dalek` در Rust (در 4B.3).
