# سند طراحی Phase 4B: دیتاست، آموزش شبکه عصبی، کالیبراسیون و امضای دیجیتال

> **وضعیت:** سند طراحی پیش از کدنویسی. هیچ کد اجرایی، اسکریپت آموزشی یا دیتاستی تولید نشده است، مسیر عملیاتی Native NN دست‌نخورده است و قفل امنیتی Phase 4A.2 (`is_ready = false`) همچنان فعال است.

---

## ۱. نمودار جریان داده (End-to-End Data & Signing Pipeline)

```mermaid
flowchart TB
    Gen["1. تولید موقعیت (Self-Play + Targeted Regime Sampling)"] --> Dedup["2. فیلتر تکراری و حذف نشت (Game-Level Split + BoardKey Check vs Blind Corpus)"]
    Dedup --> Teacher["3. برچسب‌گذاری با Teacher خارجی (GnuBG CLI External Process @ 2-ply)"]
    Teacher --> Validate["4. کنترل صحت برچسب (Sum=1, Bounds, Metadata, Reject Malformed)"]
    Validate --> Train["5. آموزش آفلاین PyTorch (3 مدل مستقل: Contact / Race / Backgame)"]
    Train --> Calib["6. کالیبراسیون Temperature Scaling + ارزیابی (ECE, Brier, MAED)"]
    Calib --> Export["7. خروجی .bgmodel (fe-216-v1) + محاسبه Weight L2 & SHA-256"]
    Export --> Sign["8. امضای دیجیتال Ed25519 آفلاین (Private Key خارج از مخزن)"]
    Sign --> Verify["9. تأیید در Rust Loader با Trusted Public Key -> is_ready = true"]
```

---

## ۲. منابع داده، نقش GNU Backgammon به‌عنوان Teacher و ملاحظات مجوز

1. **نقش `GNU Backgammon` (فقط به‌عنوان Teacher خارجی):**
   - برای تولید برچسب‌های اولیه باکیفیت، از `GNU Backgammon` (`gnubg -t -q`) از طریق **External Process Integration** در عمق `GnuBG 2-ply` (`2-roll lookahead`) استفاده می‌شود.
   - **مرز حقوقی GPLv3:** هیچ فایل `.weights` یا کد منبع C متعلق به GNU Backgammon کپی یا تبدیل نمی‌شود. برنامه صرفاً خروجی‌های ارزیابی CLI را به‌عنوان داده برچسب‌گذاری مصرف می‌کند و وزن‌های آموزش‌دیده در PyTorch (`MLP` مستقل با معماری و ویژگی‌های `fe-216-v1` خودمان) کاملاً متعلق به پروژه است.
2. **ترکیب با داده‌های Self-Play و TD($\lambda$):**
   - موقعیت‌ها از بازی‌های Self-Play تولیدشده توسط موتور قوانین خودمان استخراج می‌شوند و در گام‌های بعدی با برچسب‌های Teacher (و در صورت نیاز مقایسه با `GameOutcome`) آموزش می‌بینند.

---

## ۳. روش تولید موقعیت‌های آموزشی برای هر ۳ رژیم و ساختار دیتاست

### ۳.۱. هدف حجم و تنوع موقعیت‌ها (مجموع اولیه پیشنهادی: `۳۰۰,۰۰۰` موقعیت)
| رژیم (`BoardClassifier`) | سهم پیشنهادی | روش تولید موقعیت |
|---|---|---|
| **Contact** | `۱۵۰,۰۰۰` موقعیت | بازی‌های Self-Play متنوع (افتتاحیه، Blitz، Holding، Prime-vs-Prime) با نمونه‌برداری تصادفی از نوبت‌های مختلف هر دست |
| **Race** | `۷۵,۰۰۰` موقعیت | موقعیت‌های Race استخراج‌شده از Self-Play + موقعیت‌های Race تصادفی قانونی (تعداد مهره ۶ تا ۱۵ در هر طرف پیش از ورود کامل به Bear-off DB) |
| **Backgame** | `۷۵,۰۰۰` موقعیت | فیلتر کردن بازی‌های Self-Play که وارد `Regime::Backgame` می‌شوند + شروع بازی از موقعیت‌های بذر `Backgame` (۲ لنگر در ۱۹..۲۴ با عقب‌ماندگی Pip) و ادامه Self-Play |

### ۳.۲. ساختار رکورد دیتاست (`Parquet` / `JSONL`)
هر رکورد شامل فیلدهای اجباری زیر است:
- `game_id: String` (شناسه یکتای دست بازی برای Group Split)
- `board_key: String` (۲۶ کاراکتر تخته در XGID برای تشخیص نشت)
- `full_state_key: String` (برای حذف تکرار دقیق)
- `regime: "Contact" | "Race" | "Backgame"`
- `player_perspective: "White" | "Black"`
- `features_216: [f32; 216]` (یا `Board` خام برای بازسازی توسط `fe-216-v1`)
- `target_q6: [f64; 6]` (`[q_W1, q_WG, q_WBG, q_L1, q_LG, q_LBG]`)
- `target_cubeless_eq: f64`
- `teacher_version: String` (مثلاً `"gnubg-1.08.003"`)
- `teacher_lookahead_rolls: u8` (`2`)
- `label_contract_version: "lc-6class-v1"`
- `seed: u64`

---

## ۴. پروتکل کنترل صحت برچسب‌ها و جلوگیری از نشت داده

1. **اعتبارسنجی برچسب Teacher:**
   - تمام ۶ احتمال باید در `[0, 1]` باشند و $|\sum_{i=0}^5 q_i - 1.0| \le 0.003$ برقرار باشد (با تبدیل ۶تایی به `ProbabilityVector` و عبور از `validate()`). هر خروجی ناقص یا نامعتبر دور ریخته می‌شود.
2. **جلوگیری از Data Leakage:**
   - **Game-Level Group Split:** ۸۰٪ `Train`، ۱۰٪ `Validation`، ۱۰٪ `Internal Test` بر اساس `game_id`.
   - **حذف تکراری‌های `BoardKey`:** هیچ `board_key` موجود در `Validation`، `Internal Test` یا فایل قفل‌شده `Blind Benchmark Corpus` اجازه حضور در `Train` را ندارد.

---

## ۵. معماری، روش آموزش ۳ مدل مستقل و کالیبراسیون

### ۵.۱. معماری سازگار با `.bgmodel` فعلی (`format_version = "1.0"`, `fe-216-v1`)
با توجه به پشتیبانی لودر فعلی از لایه‌های `Linear` و توابع فعال‌سازی `SiLU` / `ReLU` / `Linear`:
- **مدل `Contact` و `Backgame`:** `216 -> 256 (SiLU) -> 256 (SiLU) -> 6 (Linear)` (~۱۲۳,۰۰۰ پارامتر برای هر مدل).
- **مدل `Race`:** `216 -> 128 (SiLU) -> 128 (SiLU) -> 6 (Linear)` (~۴۵,۰۰۰ پارامتر).

### ۵.۲. آموزش و کالیبراسیون
- **تابع Loss:** $\mathcal{L} = \mathcal{L}_{\text{KL / CrossEntropy}}(\mathbf{q}_{\text{pred}}, \mathbf{q}_{\text{target}}) + 0.25 \cdot \mathcal{L}_{\text{Huber}}(E_{\text{pred}}, E_{\text{target}})$.
- **بهینه‌ساز:** `AdamW` (`lr = 1e-3`, `weight_decay = 1e-4`), Cosine Annealing, Early Stopping روی `Validation Loss`.
- **کالیبراسیون Temperature Scaling:** تنظیم $T > 0$ روی مجموعه `Validation` برای کمینه‌سازی Negative Log-Likelihood.

---

## ۶. معیارهای کمی ارزیابی و پذیرش مدل (Acceptance Criteria)

مدل‌های آموزش‌دیده تنها در صورت پاس کردن **تمام** شروط زیر روی مجموعه **Internal Test** (`10%` مستقل) پذیرفته می‌شوند:

| معیار | `Race` | `Contact` | `Backgame` |
|---|---|---|---|
| **ECE (Expected Calibration Error روی Win/G/BG)** | `≤ 0.015` | `≤ 0.020` | `≤ 0.025` |
| **Brier Score (روی احتمال برد $p_0$)** | `≤ 0.12` | `≤ 0.16` | `≤ 0.18` |
| **MAED (میانگین اختلاف مطلق Equity با Teacher)** | `≤ 0.012` | `≤ 0.020` | `≤ 0.030` |
| **Best-Move Agreement (`L=0` در برابر Teacher `L=0`)** | `≥ 90%` | `≥ 86%` | `≥ 83%` |
| **Top-2 Agreement** | `≥ 97%` | `≥ 95%` | `≥ 93%` |

---

## ۷. طراحی کامل امضای دیجیتال (`Ed25519`) و اتصال به `.bgmodel`

1. **الگوریتم:** **`Ed25519`** (`ed25519-dalek` در Rust و `cryptography` در اسکریپت امضای آفلاین Python).
2. **پیام متعارف امضا (`Signing Digest`):**
   - پیش از امضا، یک `BgModelHeader` بدون `signature_hex` (یعنی `signature_hex = None`) سریالایز شده و پیام امضا به شکل زیر ساخته می‌شود:
     $$\mathbf{M} = \text{SHA-256}(\texttt{"BGMODEL1-SIG-V1"} \;\|\; \text{header\_json\_without\_sig} \;\|\; \text{tensor\_bytes})$$
   - امضای ۶۴ بایتی `Ed25519` روی $\mathbf{M}$ تولید و به‌صورت ۱۲۸ کاراکتر Hex در فیلد `provenance.signature_hex` قرار می‌گیرد.
   - سپس `sha256_payload` فایل `.bgmodel` مطابق قرارداد فعلی `model.rs` روی `[header_len || header_json_with_sig || tensor_bytes]` محاسبه می‌شود.
3. **کلید عمومی مورد اعتماد (`Trusted Public Key`):**
   - کلید خصوصی `Ed25519` **هرگز** در مخزن Git قرار نمی‌گیرد و فقط روی سیستم توسعه‌دهنده/CI امن نگهداری می‌شود.
   - کلید عمومی ۳۲ بایتی (`[u8; 32]`) در کلاینت Rust (`NativeNnSkeleton`) ثبت می‌شود. در صورت نبود کلید یا نامعتبر بودن امضا روی $\mathbf{M}$، لودر Fail-Closed عمل کرده و `is_ready = false` می‌ماند.
4. **مدیریت نسخه:** `format_version = "1.0"`، `feature_schema_version = "fe-216-v1"`؛ هر تغییر در ویژگی‌ها نیازمند ارتقای `fe-216-v2` و بازآموزی است.

---

## ۸. برآورد منابع سخت‌افزاری، زمان اجرا و تقسیم‌بندی Phase 4B

- **برآورد سخت‌افزار و زمان:**
  - تولید `300k` برچسب با `gnubg` در `2-ply`: ~۲ تا ۶ ساعت روی CPU ۸ هسته‌ای (قابل تقسیم دسته‌ای و Checkpoint).
  - آموزش PyTorch هر ۳ مدل MLP (~۳۰۰k پارامتر مجموع): ~۵ تا ۱۵ دقیقه روی CPU یا ~۲ دقیقه روی GPU.
  - حجم فایل‌ها: دیتاست ~۱۵۰ مگابایت؛ مجموع ۳ فایل `.bgmodel` نهایی **زیر ۱.۵ مگابایت**.
- **تقسیم‌بندی اجرایی Phase 4B (هر زیرمرحله نیازمند تأیید مجزا):**
  - **4B.1 (Data Pipeline):** اسکریپت تولید موقعیت + Teacher Labeling + Leakage Filter + تست صحت دیتاست.
  - **4B.2 (Training & Calibration):** اسکریپت PyTorch + کالیبراسیون Temperature + گزارش `ECE`/`Brier`/`MAED` و صدور `.bgmodel`.
  - **4B.3 (Ed25519 Verification in Rust):** افزودن `ed25519-dalek` به `model.rs`، فعال‌سازی بررسی امضا در `verify_operational_provenance()` و تست امضای معتبر در برابر امضای جعلی.
- **ریسک‌ها و راهکارها:**
  - *کمبود داده Backgame:* استفاده از بذرهای هدفمند Backgame و نظارت بر توزیع رژیم‌ها.
  - *Overfitting یا کالیبراسیون ضعیف:* Early Stopping + `BoardKey` deduplication + `Temperature Scaling`.
  - *لو رفتن کلید امضا:* نگهداری کلید خصوصی خارج از Git و جداسازی کلید تست از کلید عملیاتی.
