# سند طراحی Phase 4B (نسخه بازبینی‌شده — Revision 2)

> **وضعیت:** سند طراحی پیش از کدنویسی. هیچ کد اجرایی، تست، اسکریپت آموزشی، دیتاست یا فایل مدلی ایجاد نشده است؛ Phase 4B.1 هنوز مجوز اجرا ندارد و قفل امنیتی Phase 4A.2 (`trusted_public_key = None`, `is_ready = false` در `src-tauri/src/neural/model.rs`) دست‌نخورده باقی می‌ماند.

---

## ۱. نمودار جریان داده (End-to-End Pipeline)

```mermaid
flowchart TB
    Gate["0. پیش‌شرط 4B.1: ثبت Transcript واقعی gnubg در محیط هدف"] --> Gen["1. تولید موقعیت (SelfPlay + SyntheticRace + SeededBackgame)"]
    Gen --> Valid["2. اعتبارسنجی قانونی اختصاصی هر منشأ + برچسب origin_kind"]
    Valid --> Dedup["3. Split روی GameGroupId + FeatureHash + BoardKeyCanonical"]
    Dedup --> Teacher["4. برچسب‌گذاری Teacher (gnubg -t -q @ 2-ply Cubeless)"]
    Teacher --> LCheck["5. تبدیل به target_q6 و اعتبارسنجی (Sum=1 ± 0.003)"]
    LCheck --> Pilot["6. Pilot (5,000 per regime) و برآورد واقعی منابع"]
    Pilot --> Train["7. آموزش PyTorch (3 MLP با AdamW + Cosine + EarlyStop)"]
    Train --> Calib["8. کالیبراسیون Temperature صرفاً روی Validation"]
    Calib --> Eval["9. ارزیابی آماری (Log Loss, Brier, ECE, MAED + GameGroupId Bootstrap CI)"]
    Eval --> Sign["10. امضای باینری متعارف Ed25519 روی SignedModelManifest -> .bgmodel"]
    Sign --> Verify["11. تطبیق Manifest با Header/Tensors + Keyring در Rust Loader (فاز 4B.3)"]
```

---

## ۲. قرارداد کامل `SignedModelManifest` و امضای `Ed25519`

### ۲.۱. نگاشت به ساختار واقعی `.bgmodel` (`src-tauri/src/neural/model.rs`)
قالب باینری فعلی `.bgmodel` تغییر ساختاری نمی‌دهد:
```text
[8B magic "BGMODEL1"][32B sha256_payload][4B header_len u32 LE][header_json][tensor_bytes f32 LE]
```
در **Phase 4B.3**، ساختار `BgModelHeader` فیلد اختیاری `manifest: Option<SignedModelManifest>` را دریافت می‌کند (همگام با `provenance.signature_hex`) تا تمام فراداده‌های مورد نیاز امضا و بازبینی یکجا در `header_json` (تحت پوشش `sha256_payload`) ذخیره و توسط Rust Loader بازیابی شوند:

```rust
pub struct SignedModelManifest {
    pub manifest_version: u32,          // = 1
    pub key_id: String,                 // شناسه کلید امضاکننده در TrustedKeyring
    pub format_version: String,         // "1.0"
    pub model_version: String,
    pub feature_schema_version: String, // "fe-216-v1"
    pub model_role: ModelRole,          // TrainedOperational
    pub regime_id: Regime,              // Race | Backgame | Contact
    pub layer_spec: Vec<LayerSpec>,
    pub mean_opt: Option<Vec<f32>>,     // پوشش کامل بردار نرمال‌سازی (216 float)
    pub scale_opt: Option<Vec<f32>>,    // پوشش کامل بردار مقیاس (216 float)
    pub temperature: f32,
    pub training_run_id: String,
    pub dataset_id: String,
    pub dataset_sha256_hex: String,     // 64 hex chars (32B)
    pub training_games: u64,
    pub validation_ece: f64,
    pub eval_report_sha256_hex: String, // 64 hex chars (32B)
    pub declared_weight_l2_norm: f32,
    pub tensor_sha256_hex: String,      // 64 hex chars = SHA-256(tensor_bytes)
}
```

### ۲.۲. پیام متعارف باینری مستقل از زبان (`BGMODEL1-SIG-V1`)
تمام رشته‌ها با پیشوند طول `u32 LE` + بایت‌های UTF-8 بدون BOM و تمام اعداد به‌صورت **Little-Endian** بسته‌بندی می‌شوند:

1. `prefix`: `"BGMODEL1-SIG-V1"` (`15 bytes` ASCII)
2. `manifest_version`: `u32 LE` (`1`)
3. `key_id`: `u32 len + UTF-8`
4. `format_version`: `u32 len + UTF-8`
5. `model_version`: `u32 len + UTF-8`
6. `feature_schema_version`: `u32 len + UTF-8`
7. `model_role`: `u8` (`0 = TestSynthetic`, `1 = TrainedOperational`)
8. `regime_id`: `u8` (`0 = Race`, `1 = Backgame`, `2 = Contact`)
9. `layer_count`: `u32 LE`، و برای هر لایه: `(in_dim: u32 LE, out_dim: u32 LE, activation: u8 {0=Linear, 1=ReLU, 2=SiLU})`
10. `has_mean_opt`: `u8` (`0` یا `1`)؛ در صورت `1`: `mean_len: u32 LE` + `mean_len × 4 bytes` (`f32::to_le_bytes()`)
11. `has_scale_opt`: `u8` (`0` یا `1`)؛ در صورت `1`: `scale_len: u32 LE` + `scale_len × 4 bytes` (`f32::to_le_bytes()`)
12. `temperature_bits`: `u32 LE` (`f32::to_bits()`)
13. `training_run_id`: `u32 len + UTF-8`
14. `dataset_id`: `u32 len + UTF-8`
15. `dataset_sha256`: `32 bytes`
16. `training_games`: `u64 LE`
17. `validation_ece_bits`: `u64 LE` (`f64::to_bits()`)
18. `eval_report_sha256`: `32 bytes`
19. `declared_weight_l2_bits`: `u32 LE` (`f32::to_bits()`)
20. `tensor_sha256`: `32 bytes` (`SHA-256(tensor_bytes)`)

- **فرآیند امضا:** $\mathbf{d} = \text{SHA-256}(\text{canonical\_bytes})$؛ امضای ۶۴ بایتی `Ed25519` روی $\mathbf{d}$ تولید و به‌صورت ۱۲۸ کاراکتر Hex در `provenance.signature_hex` ذخیره می‌شود.

### ۲.۳. الزام تطبیق کامل در Rust Loader (Phase 4B.3)
پیش از پذیرش هر مدل به‌عنوان `TrainedOperational`، Loader موظف است به ترتیب زیر عمل کند و در کوچک‌ترین عدم تطابق، مدل را رد (`Err`) کند:
1. تأیید `sha256_payload` فایل `.bgmodel` و پارس `BgModelHeader` و `tensor_bytes`.
2. الزام وجود `manifest: Some(m)` و `provenance: Some(p)` و `header.model_role == ModelRole::TrainedOperational`.
3. **تطبیق فیلدبه‌فیلد Manifest با Header و Tensorهای واقعی:**
   - برابری دقیق `m.format_version == header.format_version`، `m.model_version == header.model_version`، `m.feature_schema_version == header.feature_schema_version`، `m.model_role == header.model_role`، `m.regime_id == header.regime_id`، و `m.layer_spec == header.layer_spec`.
   - برابری بیت‌به‌بیت `m.temperature.to_bits() == header.temperature.to_bits()`.
   - برابری بیت‌به‌بیت `m.mean_opt` با `header.mean_opt` و `m.scale_opt` با `header.scale_opt` (با استفاده از `f32::to_bits()`).
   - برابری `m.training_run_id == p.training_run_id`، `m.dataset_id == p.dataset_id`، `m.training_games == p.training_games`، `m.validation_ece.to_bits() == p.validation_ece.to_bits()` و `m.declared_weight_l2_norm.to_bits() == p.declared_weight_l2_norm.to_bits()`.
   - محاسبه `actual_tensor_sha256 = SHA-256(tensor_bytes)` و الزام برابری دقیق با `m.tensor_sha256_hex`.
   - کنترل `actual_weight_l2_norm > MIN_OPERATIONAL_WEIGHT_L2` و تطابق با `declared_weight_l2_norm` با تلرانس `1e-2`.
4. **Keyring، چرخش (`Rotation`) و ابطال (`Revocation`):**
   - جستجوی `m.key_id` در جدول `TRUSTED_KEYRING: &[TrustedKeyringEntry]` شامل `{ key_id, public_key_32b, min_manifest_version, is_revoked }`.
   - رد فوری اگر `key_id` یافت نشود، `is_revoked == true` باشد، یا `m.manifest_version < entry.min_manifest_version` باشد.
   - کلید خصوصی `Ed25519` **مطلقاً خارج از مخزن Git و خارج از CI عمومی** نگهداری می‌شود.
5. **تأیید رمزنگاری:** بازسازی `canonical_bytes` از مقادیر تأییدشده، محاسبه `d = SHA-256(canonical_bytes)` و اجرای `VerifyingKey::verify_strict(&d, &sig)`.

### ۲.۴. بردار آزمایشی کامل بین‌زبانی (Cross-Language Test Vector)
با ورودی ثابت زیر (مجموع دقیق **۲۰۰ بایت**):
- `prefix = "BGMODEL1-SIG-V1"` (`15B`)
- `manifest_version = 1` (`4B`)
- `key_id = "k1"` (`4+2 = 6B`)
- `format_version = "1.0"` (`4+3 = 7B`)
- `model_version = "m1"` (`4+2 = 6B`)
- `feature_schema_version = "fe-216-v1"` (`4+9 = 13B`)
- `model_role = 1 (TrainedOperational)` (`1B`), `regime_id = 2 (Contact)` (`1B`)
- `layer_count = 1` (`4B`), `layer[0] = (216, 6, Linear=0)` (`9B`)
- `has_mean_opt = 0` (`1B`), `has_scale_opt = 0` (`1B`)
- `temperature = 1.0` (`0x3f800000`, `4B`)
- `training_run_id = "r1"` (`4+2 = 6B`), `dataset_id = "d1"` (`4+2 = 6B`)
- `dataset_sha256 = [0x00; 32]` (`32B`)
- `training_games = 1` (`8B`), `validation_ece = 0.01` (`0x3f847ae147ae147b`, `8B`)
- `eval_report_sha256 = [0x00; 32]` (`32B`)
- `declared_weight_l2 = 1.0` (`0x3f800000`, `4B`)
- `tensor_sha256 = [0x00; 32]` (`32B`)

خروجی‌های قطعی محاسبه‌شده (شمارش ۳۲ بایت نخست شامل `15 + 4 + 6 + 7 = 32 bytes`):
- **۳۲ بایت اول (Hex):** `42474d4f44454c312d5349472d563101000000020000006b3103000000312e30`
- **SHA-256 Digest (`d`, 32B Hex):** `2195b91568d7362435d316f00acbc40276141bdc3a7edb135d5437edd884e36c`
- **Test-Only RFC 8032 Private Seed (هرگز عملیاتی نیست):** `9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60`
- **Public Key (32B Hex):** `d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a`
- **Ed25519 Signature روی `d` (64B Hex):** `08be83dc26b41e7f847995d46504947a3e978e8c445be3ac767f13ab26d78db0ffa52f4a26195d2fd23909dc1b3cd3c7c6d253f1e62031f05d21d406cee6e30b`
- **نتیجه Verify در Python و Rust:** `True` / `Ok(())`

---

## ۳. قرارداد برچسب‌گذاری Teacher (`GNU Backgammon`) — نیازمند اثبات عملی پیش از 4B.1

### ۳.۱. هم‌ترازی با `GnuBgAdapter` و وضعیت فعلی (`PENDING REAL TRANSCRIPT`)
در کد فعلی `src-tauri/src/engine/gnubg.rs`، فرآیند خارجی با `gnubg -t -q` اجرا می‌شود و متد `analyze_hint` دستورات زیر را می‌فرستد:
```text
set confirm new off
set evaluation chequerplay evaluation plies <plies>
set evaluation cube evaluation plies <plies>
set xgid <XGID>
set dice <d1> <d2>
hint <max_moves>
```
و خروجی احتمال‌ها با `parse_prob_line` در قالب `0.542  0.142  0.008 - 0.458  0.051  0.003` پارس می‌شود.

> **تصریح صریح وضعیت فعلی:** باینری `gnubg` / `gnubg-cli` در محیط فعلی سیستم نصب **نیست**؛ بنابراین در این نسخه هیچ Transcript واقعی از اجرای `gnubg` روی دیسک تولید نشده است. دستورات ارزیابی موقعیت بدون تاس (`eval` و `set evaluation chequerplay evaluation cubeful off`) در وضعیت **پیش‌نویسِ تأییدنشده (`DRAFT — PENDING REAL TRANSCRIPT`)** قرار دارند و **به‌عنوان قرارداد قطعی معرفی نمی‌شوند**.

### ۳.۲. پیش‌شرط اجباری پیش از شروع Phase 4B.1 (Teacher Verification Gate)
پیش از اجرای Pilot 4B.1، نصب `gnubg` در محیط اجرا و ثبت یک Transcript واقعی و کامل الزامی است تا ۴ مورد زیر تجربی اثبات شوند:
1. نسخه دقیق `gnubg --version` (و وضعیت پیش‌فرض Bearoff DB).
2. پذیرفته شدن دستور `set evaluation chequerplay evaluation cubeful off` و `eval` برای یک `XGID` مشخص و تولید خط ۶ احتمالی `(Win, Wg, Wbg, Lose, Lg, Lbg)`.
3. اثبات اینکه خروجی `eval` برای `XGID` با `turn = 1` و `turn = -1` همواره از دید **Player-on-Roll (`Self`)** است (بدون نیاز به معکوس‌سازی بردار، یا تعیین فرمول تبدیل دقیق در صورت تفاوت).
4. اثبات هم‌ارزی `plies = 2` با `lookahead_rolls = 2` در گزارش خروجی (`Cubeless 2-ply`).

- **روش جایگزین معتبر (Fallback) در صورت عدم پشتیبانی `eval`:** اگر در نسخه هدف `gnubg` دستور `eval` خط ۶ احتمالی مدنظر را تولید نکند، برچسب‌گذاری از مسیر اثبات‌شده `hint` (مشابه `GnuBgAdapter::analyze_hint` با ارزیابی نتیجه هر حرکت یا پارس مستقیم خروجی `hint` / اسکریپت `gnubg` در حالت CLI) بازطراحی و مجدداً پیش از Pilot مستند خواهد شد.

### ۳.۳. تبدیل ریاضی به `target_q6` و مرز حقوقی GPLv3
با فرض تأیید خط ۶ احتمالی `(Win, Wg, Wbg, Lose, Lg, Lbg)`:
- `q_W1 = Win - Wg`, `q_WG = Wg - Wbg`, `q_WBG = Wbg`, `q_L1 = Lose - Lg`, `q_LG = Lg - Lbg`, `q_LBG = Lbg`
- اعتبارسنجی: تمام مقادیر در `[-0.002, 1.002]` و $|\sum q_i - 1.0| \le 0.003$.
- **مرز حقوقی GPLv3:** هیچ کد منبع، باینری یا `.weights` از `GNU Backgammon` کپی نمی‌شود. وضعیت حقوقی بازتوزیع دیتاست و وزن‌های حاصل پیش از انتشار عمومی/تجاری به‌طور مستقل بررسی خواهد شد.

---

## ۴. اعتبارسنجی قانونی موقعیت‌ها (تفکیک `SelfPlay` و مصنوعی)

> **محدودیت صریح کد فعلی (`src-tauri/src/core/board.rs`):** متد فعلی `Board::is_valid()` تنها شرط `total_checkers(White) == 15 && total_checkers(Black) == 15` (مجموع مهره‌های روی تخته، Bar و Off) را بررسی می‌کند. این متد به تنهایی قانونی بودن تاریخچه حرکت‌ها، قابل‌دستیابی بودن چیدمان یا معتبر بودن موقعیت‌های مصنوعی `SyntheticRace` و `SeededBackgame` را **تضمین نمی‌کند**.

بنابراین در Phase 4B.1 اعتبارسنجی به‌صورت سه‌گانه و مجزا انجام می‌شود:
1. **`SelfPlay` (تاریخچه کامل قانونی):**
   - صرفاً از `Board::standard()` با زنجیره انتقال‌های قانونی `MoveGen` تولید می‌شود؛ هر گام باید `board.is_valid()`, `!board.is_game_over()`, عدم هم‌پوشانی دو رنگ در یک خانه و قوانین اجباری ورود از Bar و Bear-off را رعایت کند.
2. **`SyntheticRace` (اعتبارسنج مستقل Race):**
   - `board.is_valid() && !board.is_game_over()`
   - `bar == [0, 0]` و هیچ خانه‌ای دارای مهره هم‌زمان هر دو رنگ نباشد.
   - شرط قطعی `w_max < b_min` و `classify_board(board) == Regime::Race`.
   - تعداد مهره‌های روی تخته برای هر بازیکن بین `1..=15` (`off < 15`) و انطباق با قوانین Bear-off (مهره‌ای پشت نقطه ۶ نباشد اگر مهره‌ای قبلاً `off` شده است).
3. **`SeededBackgame` (اعتبارسنج مستقل Backgame):**
   - `board.is_valid() && !board.is_game_over()` و عدم هم‌پوشانی رنگ‌ها در خانه‌ها.
   - دارا بودن حداقل ۲ لنگر ($\ge 2$ مهره در هر نقطه) در خانه حریف (`19..=24` در مختصات نسبی بازیکن عقب‌افتاده)، `pip_deficit >= 20` و `classify_board(board) == Regime::Backgame`.
   - **تضمین قانونی بودن وضعیت مصنوعی:** پس از ساخت بذر، حداقل ۱ تا ۴ نیم‌حرکت قانونی از طریق `MoveGen` روی آن اجرا شده و فقط موقعیت‌های دارای حداقل یک حرکت قانونی در تاس‌های ممکن پذیرفته می‌شوند تا موقعیت بن‌بست یا غیرممکن وارد دیتاست نشود.
- **گزارش‌دهی مجزا:** تمام آمارهای Pilot، دیتاست و ارزیابی روی `Internal Test` علاوه بر گزارش تجمیعی، به‌صورت **تفکیک‌شده برای `SelfPlay` خالص** در برابر `SyntheticRace` / `SeededBackgame` گزارش می‌شوند.

---

## ۵. جلوگیری از نشت داده (`Data Leakage`) و Cluster Bootstrap

### ۵.۱. چهار کلید شناسایی و تفکیک
1. **`GameGroupId`:** شناسه یکتای بازی (`game_id`)؛ واحد پایه Split و Bootstrap.
2. **`FeatureHash`:** `SHA-256` روی بایت‌های دقیق `864B` خروجی `encode_features(board, perspective)` (`fe-216-v1` به صورت `216 × f32 LE`).
3. **`CheckerStateKey`:** `(XGID_board(B), turn)`.
4. **`BoardKeyCanonical`:** `min(XGID_board(B), XGID_board(swap_colors(B)))` — تشخیص تقارن رنگ‌ها.

### ۵.۲. سیاست قطعی Split و حذف هم‌پوشانی (بدون سوگیری به نفع Train)
1. **گام ۱ (Split):** تقسیم `80% Train / 10% Validation / 10% Internal Test` در سطح `GameGroupId` (برای `SyntheticRace` نیز هر بذر یک `GameGroupId` مستقل دارد).
2. **گام ۲ (کنترل تکرار درون‌بخشی):** حذف تکراری‌های `FeatureHash` و `CheckerStateKey` **به‌طور مستقل درون هر مجموعه** (`Train`, `Val`, `Test`).
3. **گام ۳ (کنترل تقارن و هم‌پوشانی بین‌مجموعه‌ای با `BoardKeyCanonical`):**
   - هر نمونه که `BoardKeyCanonical` آن در `Blind Benchmark Corpus` (`benchmarks/blind_corpus_v1.jsonl`) وجود داشته باشد از هر سه مجموعه حذف می‌شود.
   - اگر یک `BoardKeyCanonical` به‌طور هم‌زمان در بیش از یک مجموعه ظاهر شود، بر اساس سیاست قطعی زیر عمل شده و شمارش دقیق حذفیات هر مجموعه در گزارش ثبت می‌شود:
     - هم‌پوشانی `(Train, Test)` یا `(Train, Val)` $\implies$ **حذف از `Train`** (تا `Train` هرگز موقعیت‌های ارزیابی را ندیده باشد).
     - هم‌پوشانی `(Val, Test)` $\implies$ **حذف از `Val`** (حفظ خلوص `Internal Test`).

---

## ۶. معماری دقیق ۳ مدل، تنظیمات آموزش و کالیبراسیون

### ۶.۱. معماری سه شبکه MLP (منطبق با `FEATURE_DIM = 216`, `MODEL_OUTPUT_DIM = 6`)
همه لایه‌های پنهان از `Activation::SiLU` و لایه خروجی از `Activation::Linear` (Logits خام) استفاده می‌کنند:
- **`Race`:** `216 -> 128 (SiLU) -> 64 (SiLU) -> 6 (Linear)` (~`36,358` پارامتر)
- **`Contact`:** `216 -> 256 (SiLU) -> 128 (SiLU) -> 64 (SiLU) -> 6 (Linear)` (~`96,838` پارامتر)
- **`Backgame`:** `216 -> 256 (SiLU) -> 128 (SiLU) -> 64 (SiLU) -> 6 (Linear)` (~`96,838` پارامتر)
- مجموع کل پارامترهای ۳ مدل (~`230k`) کاملاً درون سقف `MAX_LAYER_DIM = 2048` و `MAX_TOTAL_PARAMS = 10_000_000` در `model.rs` است. ورودی قبل از لایه اول با `mean_opt` و `scale_opt` محاسبه‌شده **صرفاً روی مجموعه `Train`** استانداردسازی می‌شود.

### ۶.۲. تابع هزینه، بهینه‌ساز و بازتولیدپذیری (`Reproducibility`)
- **تابع Loss (میانگین روی Batch — `reduction = "mean"`):**
  $$\mathcal{L} = \text{CrossEntropy}(\mathbf{z}_{\text{pred}}, \mathbf{q}_{\text{target}}) + 0.25 \cdot \text{Huber}_{\delta=0.1}(E_{\text{pred}}, E_{\text{target}})$$
  که در آن $\mathbf{q}_{\text{pred}} = \text{Softmax}(\mathbf{z}_{\text{pred}})$ و $E_{\text{pred}} = (q_{W1} - q_{L1}) + 2(q_{WG} - q_{LG}) + 3(q_{WBG} - q_{LBG})$.
- **بهینه‌ساز و زمان‌بند:** `AdamW` (`lr = 1e-3`, `weight_decay = 1e-4`), `CosineAnnealingLR` (`T_max = 60`, `eta_min = 1e-5`), `batch_size = 256`, `Early Stopping` با `patience = 10` روی `Validation Loss`.
- **کالیبراسیون Temperature Scaling:** پارامتر $T > 0$ **صرفاً روی مجموعه `Validation`** با کمینه‌سازی Negative Log-Likelihood بهینه‌سازی می‌شود.
- **ممنوعیت مطلق استفاده از `Internal Test`:** مجموعه `Internal Test` هرگز برای انتخاب معماری، تنظیم Hyperparameter، Early Stopping یا تعیین `Temperature` استفاده نمی‌شود و فقط یک‌بار برای گزارش نهایی ارزیابی می‌گردد.
- **Reproducibility:** ثبت `seed` ثابت (`seed = 42` برای Split/Training و ثبت در متادیتا)، `torch.use_deterministic_algorithms(True)` و ذخیره کامل نسخه‌های کتابخانه‌ها در گزارش ارزیابی.

---

## ۷. معیارهای آماری، Baselineها و تفکیک Calibration از Outcome

### ۷.۱. فرمول‌های دقیق معیارها (روی `Internal Test` با $N$ موقعیت)
1. **Multi-class Log Loss (روی ۶ کلاس مجزا $k \in \{1..6\}$):**
   $$\text{LogLoss} = -\frac{1}{N} \sum_{i=1}^{N} \sum_{k=1}^{6} q^{\text{target}}_{i,k} \log(\text{clip}(\hat{q}_{i,k}, 10^{-15}, 1))$$
2. **Multi-class Brier Score (روی ۶ کلاس مجزا):**
   $$\text{Brier}_6 = \frac{1}{N} \sum_{i=1}^{N} \sum_{k=1}^{6} (\hat{q}_{i,k} - q^{\text{target}}_{i,k})^2$$
3. **Binary Brier Score (برای احتمال‌های تجمعی `Win`, `Gammon`, `Backgammon`):**
   $$\text{Brier}_{\text{bin}}(p) = \frac{1}{N} \sum_{i=1}^{N} (\hat{p}_i - p^{\text{target}}_i)^2$$
   که $\hat{p}_{\text{Win}} = \hat{q}_{W1} + \hat{q}_{WG} + \hat{q}_{WBG}$، $\hat{p}_{\text{Gammon}} = \hat{q}_{WG} + \hat{q}_{WBG}$ و $\hat{p}_{\text{Backgammon}} = \hat{q}_{WBG}$ است (و به‌همین ترتیب برای هدف Teacher).
4. **ECE (جداگانه برای تجمعی `Win`, `Gammon`, `Backgammon`):**
   با $M = 15$ بازه یکنواخت روی $[0, 1]$ (یا ادغام بازه‌های مجاور به روش Adaptive در صورت $n_b < 30$):
   $$\text{ECE} = \sum_{b=1}^{M} \frac{n_b}{N} \left| \bar{p}^{\text{pred}}_b - \bar{p}^{\text{target}}_b \right|$$
5. **MAED:** $\text{MAED} = \frac{1}{N} \sum_{i=1}^{N} |\hat{E}_i - E^{\text{target}}_i|$.

### ۷.۲. Cluster Bootstrap در سطح `GameGroupId` و مقایسه زوجی با Baselineها
- تمامی بازه‌های اطمینان `95% CI` با **$B = 2,000$ بار نمونه‌گیری با جایگزینی در سطح `GameGroupId`** (نه نمونه‌های منفرد) محاسبه می‌شوند تا وابستگی آماری موقعیت‌های یک بازی حفظ شود.
- **مقایسه زوجی (Paired Difference):** روی مجموعه دقیقاً یکسان `Internal Test`، اختلاف $\Delta = \text{Metric}(\text{Model}) - \text{Metric}(\text{Baseline})$ برای هر دو Baseline (**توزیع تجربی Train** و **Ridge Regression روی `fe-216-v1`**) محاسبه و `95% Cluster Bootstrap CI` برای $\Delta$ گزارش می‌شود:
  - **معیار اصلی (Primary Outcome Gate):** برتری معنادار آماری در **Multi-class Log Loss** نسبت به هر دو Baseline با اصلاح **Holm-Bonferroni** ($\alpha = 0.05$, دو مقایسه $\implies \alpha_1 = 0.025, \alpha_2 = 0.05$).
  - **معیارهای مکمل پیش‌بینی نتیجه (Secondary):** گزارش `Multi-class Brier`، `Binary Win Brier` و `MAED` (با تفکیک از Calibration).
  - **دروازه Calibration (جداگانه از Outcome):** تحقق `ECE <= 0.025` برای هر سه خروجی تجمعی `Win`، `Gammon` و `Backgammon` پس از کالیبراسیون Temperature.
- معیارهای Move Ranking (`Best-Move Agreement` / `Top-2`) همچنان در **Phase 4C/4D** قرار دارند.

---

## ۸. برنامه Pilot مقدماتی و ریسک‌ها

پیش از تولید انبوه ۳۰۰ هزارتایی، در **Phase 4B.1** (تنها پس از عبور از دروازه Transcript واقعی `gnubg` در بخش ۳.۲) یک **Pilot محدود (`5,000` موقعیت از هر رژیم = `15,000` موقعیت کل)** اجرا می‌شود تا سرعت `gnubg 2-ply`، نرخ خطا، نرخ حذف `FeatureHash`/`BoardKeyCanonical`، حجم `JSONL` در برابر `Parquet` فشرده و توزیع `SelfPlay` در برابر مصنوعی اندازه‌گیری شوند. تولید کامل فقط پس از تأیید گزارش Pilot مجاز است.

- **ریسک‌ها و وابستگی‌ها:** نبود `gnubg` در محیط فعلی (مانع بازدارنده پیش از 4B.1)، زمان اجرای Teacher، توزیع مصنوعی در `SeededBackgame` (کنترل با گزارش مجزای `SelfPlay`) و وابستگی‌های `PyTorch`، `pyarrow`، `cryptography` و `ed25519-dalek` (در 4B.3).
