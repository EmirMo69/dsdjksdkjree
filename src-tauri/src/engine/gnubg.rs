use std::io::{Read, Write};
use std::path::PathBuf;
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use crate::core::{encode_xgid, generate_legal_moves, Board, CheckerStep, DiceRoll, MatchState, Player};
use super::contract::{
    BackgammonEngine, CubeHintAnalysis, EngineCapabilities, EngineInfo, HintAnalysisResult, ProbabilityVector,
    RankedMoveEval,
};

#[cfg(windows)]
const CREATE_NO_WINDOW: u32 = 0x0800_0000;

/// Builds a `Command` configured to run silently in the background without allocating
/// a visible console window on Windows GUI builds while preserving stdio pipes.
pub fn build_background_command(program: &str) -> Command {
    let mut cmd = Command::new(program);
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        cmd.creation_flags(CREATE_NO_WINDOW);
    }
    cmd
}

#[derive(Debug)]
pub struct GnuBgAdapter {
    executable_path: Mutex<Option<String>>,
    is_busy: AtomicBool,
    cancel_requested: Arc<AtomicBool>,
    timeout_ms: Mutex<u64>,
    version_cache: Mutex<Option<String>>,
}

impl GnuBgAdapter {
    pub fn new(custom_path: Option<String>) -> Self {
        Self::new_with_auto_detect(custom_path, Self::auto_detect_path)
    }

    fn new_with_auto_detect<F>(custom_path: Option<String>, auto_detect: F) -> Self
    where
        F: FnOnce() -> Option<String>,
    {
        // A persisted path can still point to an old, empty, or incompatible
        // executable. Keep it only when GNUbg actually responds to --version.
        // Resolve a fallback only after rejecting the configured path.
        let resolved = custom_path
            .filter(|path| Self::executable_responds(path))
            .or_else(auto_detect);
        Self {
            executable_path: Mutex::new(resolved),
            is_busy: AtomicBool::new(false),
            cancel_requested: Arc::new(AtomicBool::new(false)),
            timeout_ms: Mutex::new(15_000),
            version_cache: Mutex::new(None),
        }
    }

    pub fn set_path(&self, path: Option<String>) -> Result<(), String> {
        if self.is_busy.load(Ordering::SeqCst) {
            return Err("Cannot change engine path while analysis is running.".into());
        }
        // Keep path and version-cache updates atomic; detect_version uses the same
        // lock order so a concurrent analysis cannot observe a stale binary version.
        let mut path_guard = self.executable_path.lock().map_err(|_| "GNUbg path lock poisoned")?;
        *path_guard = path
            .filter(|s| !s.trim().is_empty())
            .filter(|candidate| Self::executable_responds(candidate))
            .or_else(Self::auto_detect_path);
        let mut cache = self.version_cache.lock().map_err(|_| "GNUbg version cache lock poisoned")?;
        *cache = None;
        Ok(())
    }

    fn executable_responds(path: &str) -> bool {
        build_background_command(path)
            .arg("--version")
            .output()
            .map(|output| output.status.success())
            .unwrap_or(false)
    }

    pub fn get_path(&self) -> Option<String> {
        self.executable_path.lock().ok().and_then(|g| g.clone())
    }

    pub fn set_timeout_ms(&self, ms: u64) -> Result<(), String> {
        if self.is_busy.load(Ordering::SeqCst) {
            return Err("Cannot change timeout while analysis is running.".into());
        }
        if let Ok(mut guard) = self.timeout_ms.lock() {
            *guard = ms.max(10);
        }
        Ok(())
    }

    pub fn cancel_active(&self) {
        // Cancellation is meaningful only while a GNUbg process is active.
        // UI actions such as starting a new match may call this while idle;
        // latching that request would incorrectly cancel the next analysis.
        if self.is_busy.load(Ordering::SeqCst) {
            self.cancel_requested.store(true, Ordering::SeqCst);
        }
    }

    /// Clear a cancellation left by a previous UI lifecycle before starting a new request.
    /// A cancellation arriving after this point remains visible to the running process loop.
    pub fn prepare_analysis(&self) -> Result<(), String> {
        if self.is_busy.load(Ordering::SeqCst) {
            return Err("Another GNU Backgammon analysis request is already running.".into());
        }
        self.cancel_requested.store(false, Ordering::SeqCst);
        Ok(())
    }

    pub fn auto_detect_path() -> Option<String> {
        // First honor normal PATH resolution. This also supports portable installs
        // and CI's temporary test-only installation.
        for executable in ["gnubg-cli.exe", "gnubg.exe", "gnubg"] {
            if let Ok(out) = build_background_command(executable).arg("--version").output() {
                if out.status.success() {
                    return Some(executable.to_string());
                }
            }
        }

        #[cfg(windows)]
        {
            // Inno Setup's default installation directory is under Program Files.
            // Check both native and 32-bit locations, using the actual Windows
            // environment rather than assuming the system drive is C:.
            let mut roots = Vec::new();
            for variable in ["ProgramFiles", "ProgramFiles(x86)"] {
                if let Some(root) = std::env::var_os(variable) {
                    roots.push(PathBuf::from(root));
                }
            }
            if let Some(local) = std::env::var_os("LOCALAPPDATA") {
                roots.push(PathBuf::from(local).join("Programs"));
            }

            for root in roots {
                for folder in ["GNU Backgammon", "gnubg"] {
                    let directory = root.join(folder);
                    for executable in ["gnubg-cli.exe", "gnubg.exe"] {
                        let candidate = directory.join(executable);
                        if candidate.is_file() {
                            let candidate = candidate.to_string_lossy().into_owned();
                            if Self::executable_responds(&candidate) {
                                return Some(candidate);
                            }
                        }
                    }
                }
            }
        }
        None
    }

    fn run_cli_session(&self, commands: &str) -> Result<(String, u64), String> {
        if self
            .is_busy
            .compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst)
            .is_err()
        {
            return Err("Another GNU Backgammon analysis request is already running.".into());
        }

        // Ensure `is_busy` is always released on exit
        struct BusyGuard<'a>(&'a AtomicBool);
        impl<'a> Drop for BusyGuard<'a> {
            fn drop(&mut self) {
                self.0.store(false, Ordering::SeqCst);
            }
        }
        let _guard = BusyGuard(&self.is_busy);
        // Check if cancellation was requested right as the job started
        if self.cancel_requested.swap(false, Ordering::SeqCst) {
            return Err("Analysis request was cancelled before process spawn.".into());
        }

        let exe = self
            .get_path()
            .ok_or_else(|| "GNU Backgammon executable is not installed or configured.".to_string())?;
        let timeout_ms = self.timeout_ms.lock().map(|g| *g).unwrap_or(15_000);

        let started = Instant::now();
        let mut command = build_background_command(&exe);
        // Windows ships a dedicated gnubg-cli.exe; the -t switch is for the
        // Unix GUI binary and is not supported by the Windows CLI executable.
        #[cfg(windows)]
        command.arg("-q");
        #[cfg(not(windows))]
        command.args(["-t", "-q"]);
        if let Some(parent) = PathBuf::from(&exe)
            .parent()
            .filter(|path| !path.as_os_str().is_empty())
        {
            command.current_dir(parent);
        }

        let mut child = command
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped())
            .spawn()
            .map_err(|e| format!("Failed to launch GNU Backgammon ('{}'): {}", exe, e))?;

        if let Some(mut stdin) = child.stdin.take() {
            let full_input = format!("{}\nquit\n", commands.trim());
            stdin
                .write_all(full_input.as_bytes())
                .map_err(|e| format!("Failed to write commands to GNU Backgammon: {}", e))?;
        }

        // Concurrently drain stdout and stderr to prevent OS pipe buffer deadlocks
        let mut stdout_pipe = child.stdout.take().ok_or("Missing stdout pipe")?;
        let mut stderr_pipe = child.stderr.take().ok_or("Missing stderr pipe")?;
        let stdout_handle = std::thread::spawn(move || {
            let mut buf = Vec::new();
            let _ = stdout_pipe.read_to_end(&mut buf);
            buf
        });
        let stderr_handle = std::thread::spawn(move || {
            let mut buf = Vec::new();
            let _ = stderr_pipe.read_to_end(&mut buf);
            buf
        });

        let exit_status = loop {
            if self.cancel_requested.load(Ordering::SeqCst) {
                let _ = child.kill();
                let _ = child.wait();
                let _ = stdout_handle.join();
                let _ = stderr_handle.join();
                return Err("Analysis request was cancelled by user.".into());
            }
            if started.elapsed() > Duration::from_millis(timeout_ms) {
                let _ = child.kill();
                let _ = child.wait();
                let _ = stdout_handle.join();
                let _ = stderr_handle.join();
                return Err(format!(
                    "GNU Backgammon analysis timed out after {} ms.",
                    timeout_ms
                ));
            }
            match child.try_wait() {
                Ok(Some(status)) => break status,
                // Short polling keeps process-exit latency low without busy-spinning.
                Ok(None) => std::thread::sleep(Duration::from_millis(5)),
                Err(e) => {
                    let _ = child.kill();
                    let _ = child.wait();
                    return Err(format!("Error waiting for GNU Backgammon process: {}", e));
                }
            }
        };

        let elapsed_ms = started.elapsed().as_millis() as u64;
        let stdout_bytes = stdout_handle.join().unwrap_or_default();
        let stderr_bytes = stderr_handle.join().unwrap_or_default();
        let stdout = String::from_utf8_lossy(&stdout_bytes).to_string();
        let stderr = String::from_utf8_lossy(&stderr_bytes).to_string();

        if !exit_status.success() {
            return Err(format!(
                "GNU Backgammon exited with status {:?}: {}",
                exit_status.code(),
                stderr.trim()
            ));
        }

        if stdout.trim().is_empty() {
            return Err(format!(
                "GNU Backgammon returned empty output. stderr: {}",
                stderr.trim()
            ));
        }

        Ok((stdout, elapsed_ms))
    }

    pub fn detect_version(&self) -> Result<String, String> {
        // Keep the executable-path lock while resolving/caching its version so a
        // concurrent set_path cannot associate an old binary's version with a new path.
        let path_guard = self.executable_path.lock().map_err(|_| "GNUbg path lock poisoned")?;
        let exe = path_guard
            .as_ref()
            .cloned()
            .ok_or_else(|| "GNU Backgammon is not installed or path not set.".to_string())?;
        let mut cache = self.version_cache.lock().map_err(|_| "GNUbg version cache lock poisoned")?;
        if let Some(version) = cache.as_ref() {
            return Ok(version.clone());
        }
        let out = build_background_command(&exe)
            .arg("--version")
            .output()
            .map_err(|e| format!("Failed to run '{} --version': {}", exe, e))?;
        if !out.status.success() {
            return Err("GNU Backgammon --version returned non-zero status.".into());
        }
        let text = String::from_utf8_lossy(&out.stdout).trim().to_string();
        let version = if text.is_empty() {
            "GNU Backgammon (version string empty)".to_string()
        } else {
            text.lines().next().unwrap_or(&text).to_string()
        };
        *cache = Some(version.clone());
        Ok(version)
    }

    pub fn info(&self) -> EngineInfo {
        let path = self.get_path();
        let version = self.detect_version().ok();
        let is_ready = path.is_some() && version.is_some();
        EngineInfo {
            capabilities: EngineCapabilities {
                engine_id: "gnubg-external".into(),
                display_name: "GNU Backgammon (External Process)".into(),
                version,
                integration_kind: "external_process".into(),
                max_lookahead_rolls: 4,
                supports_rollout: true,
                supports_bearoff_db: true,
                is_ready,
            },
            executable_path: path,
            notes: "External CLI process integration. GnuBG N-ply = N-roll lookahead (GnuBG 0-ply = static eval / XG 1-ply).".into(),
        }
    }

    pub fn analyze_hint(
        &self,
        state: &MatchState,
        lookahead_rolls: u8,
        max_moves: usize,
    ) -> Result<HintAnalysisResult, String> {
        let dice = state
            .dice
            .ok_or_else(|| "Cannot analyze checker moves when no dice are rolled.".to_string())?;
        let xgid = encode_xgid(state);
        let plies = lookahead_rolls.min(4);
        let version = self.detect_version().ok();

        let script = format!(
            "set confirm new off\n\
             set evaluation chequerplay evaluation plies {plies}\n\
             set evaluation cubedecision evaluation plies {plies}\n\
             set xgid {xgid}\n\
             set dice {d1} {d2}\n\
             hint {max_moves}",
            plies = plies,
            xgid = xgid,
            d1 = dice.d1,
            d2 = dice.d2,
            max_moves = max_moves.clamp(1, 32)
        );

        let (raw_output, elapsed_ms) = self.run_cli_session(&script)?;
        let mut moves = Self::parse_hint_output(&raw_output)?;

        if moves.is_empty() {
            return Err(format!(
                "GNU Backgammon returned no parseable moves. Raw output:\n{}",
                raw_output
            ));
        }

        for m in &mut moves {
            m.steps = resolve_gnubg_notation_steps(&state.board, state.turn, dice, &m.move_notation);
        }

        Ok(HintAnalysisResult {
            engine_id: "gnubg-external".into(),
            engine_version: version,
            lookahead_rolls: plies,
            native_ply_label: format!("GnuBG {}-ply ({}-roll lookahead)", plies, plies),
            elapsed_ms,
            moves,
            raw_output,
        })
    }

    /// Requests GNU Backgammon's native cubeful cube-decision hint for a no-dice position.
    /// The XGID carries the recorded cube owner/value, score, match length, and Crawford/Jacoby flags.
    pub fn analyze_cube_hint(
        &self,
        state: &MatchState,
        lookahead_rolls: u8,
    ) -> Result<CubeHintAnalysis, String> {
        if state.dice.is_some() {
            return Err("Cube analysis requires a position without rolled dice.".into());
        }
        let xgid = encode_xgid(state);
        let plies = lookahead_rolls.min(4);
        let version = self.detect_version().ok();
        let script = format!(
            "set confirm new off\n\
             set evaluation cubedecision evaluation plies {plies}\n\
             set xgid {xgid}\n\
             hint",
            plies = plies,
            xgid = xgid,
        );
        let (raw_output, elapsed_ms) = self.run_cli_session(&script)?;
        let mut analysis = Self::parse_cube_hint_output(&raw_output)?;
        if analysis.lookahead_rolls != plies {
            return Err(format!(
                "GNU Backgammon evaluated cube hint at {}-ply; requested {}-ply. Raw output:\n{}",
                analysis.lookahead_rolls, plies, raw_output
            ));
        }
        analysis.elapsed_ms = elapsed_ms;
        analysis.engine_version = version;
        analysis.raw_output = raw_output;
        Ok(analysis)
    }

    /// Evaluates an ordinary cube decision and its nested Beaver response
    /// in one GNUbg process. The returned Beaver equity is normalized to the
    /// four-times cube value; callers comparing it with the original cube
    /// must multiply it by four. This avoids launching the engine twice on
    /// the Auto-play path before the computer rolls.
    pub fn analyze_cube_hint_with_beaver(
        &self,
        state: &MatchState,
        lookahead_rolls: u8,
    ) -> Result<(CubeHintAnalysis, f64), String> {
        if !state.beaver_allowed()
            || state.cube.owner == Some(state.turn.opponent())
            || state.phase != crate::core::TurnPhase::NeedRollOrDouble
            || state.dice.is_some()
        {
            return Err(
                "A Beaver-enabled money-game cube decision with the cube available to the player on roll is required."
                    .into(),
            );
        }

        let mut beaver_state = state.clone();
        beaver_state.cube.value = state
            .cube
            .value
            .checked_mul(4)
            .ok_or("Beaver cube value overflowed.")?;
        beaver_state.cube.owner = Some(state.turn.opponent());
        beaver_state.cube.offered_by = None;
        beaver_state.turn = state.turn;

        let base_xgid = encode_xgid(state);
        let beaver_xgid = encode_xgid(&beaver_state);
        let plies = lookahead_rolls.min(4);
        let script = format!(
            "set confirm new off\n\
             set evaluation cubedecision evaluation plies {plies}\n\
             set xgid {base_xgid}\n\
             hint\n\
             set xgid {beaver_xgid}\n\
             eval",
            plies = plies,
            base_xgid = base_xgid,
            beaver_xgid = beaver_xgid,
        );

        let version = self.detect_version().ok();
        let (raw_output, elapsed_ms) = self.run_cli_session(&script)?;
        // The first command is a normal cube hint. In the Beaver response
        // position the opponent owns the cube, so GNUbg omits cube-action
        // rows; the second command is eval and its static row carries the
        // required cubeful equity.
        let static_eval = raw_output.find("static:").ok_or_else(|| {
            format!(
                "GNU Backgammon did not return the static Beaver evaluation. Raw output:\n{}",
                raw_output
            )
        })?;
        let mut cube = Self::parse_cube_hint_output(&raw_output)?;
        if cube.lookahead_rolls != plies {
            return Err(format!(
                "GNU Backgammon evaluated Beaver cube hint at {}-ply; requested {}-ply. Raw output:\n{}",
                cube.lookahead_rolls, plies, raw_output
            ));
        }
        let beaver_take_equity = Self::parse_no_double_equity(&raw_output[static_eval..])?;
        cube.elapsed_ms = elapsed_ms;
        cube.engine_version = version;
        cube.raw_output = raw_output;
        Ok((cube, beaver_take_equity))
    }

    /// Requests only the current position's no-double equity. This is used
    /// for nested Beaver responses where the original doubler does not own
    /// the cube and GNUbg may omit the ordinary Double, pass/take lines.
    pub fn analyze_no_double_equity(
        &self,
        state: &MatchState,
        lookahead_rolls: u8,
    ) -> Result<f64, String> {
        if state.dice.is_some() {
            return Err("Cube analysis requires a position without rolled dice.".into());
        }
        let xgid = encode_xgid(state);
        let plies = lookahead_rolls.min(4);
        let script = format!(
            "set confirm new off\n\
             set evaluation cubedecision evaluation plies {plies}\n\
             set xgid {xgid}\n\
             eval",
            plies = plies,
            xgid = xgid,
        );
        let (raw_output, _) = self.run_cli_session(&script)?;
        Self::parse_no_double_equity(&raw_output)
    }

    /// Compares continuing after a Beaver with the immediate 8x Raccoon.
    /// Both values are static cubeful equities from the original doubler's
    /// perspective; HedgeHog's Raccoon action has no second Take/Drop phase.
    pub fn analyze_raccoon_equities(
        &self,
        state: &MatchState,
        lookahead_rolls: u8,
    ) -> Result<(f64, f64), String> {
        if state.mode != crate::core::GameMode::MoneyGame
            || !state.can_raccoon()
            || state.dice.is_some()
        {
            return Err("A legal no-dice Raccoon decision is required.".into());
        }
        let doubled_value = state.cube.value.checked_mul(2)
            .ok_or("Raccoon cube value overflowed.")?;
        if state.cube_limit == 0 || doubled_value > state.cube_limit {
            return Err("Raccoon exceeds the configured cube limit.".into());
        }

        let mut raccoon_state = state.clone();
        raccoon_state.cube.value = doubled_value;
        raccoon_state.cube.owner = Some(state.turn);
        raccoon_state.cube.offered_by = None;
        raccoon_state.beaver = false;
        raccoon_state.raccoon = false;

        let current_xgid = encode_xgid(state);
        let raccoon_xgid = encode_xgid(&raccoon_state);
        let plies = lookahead_rolls.min(4);
        let script = format!(
            "set confirm new off\n\\
             set evaluation cubedecision evaluation plies {plies}\n\\
             set xgid {current_xgid}\n\\
             eval\n\\
             set xgid {raccoon_xgid}\n\\
             eval",
            plies = plies,
            current_xgid = current_xgid,
            raccoon_xgid = raccoon_xgid,
        );
        let (raw_output, _) = self.run_cli_session(&script)?;
        Self::parse_two_static_equities(&raw_output)
    }

    fn parse_two_static_equities(raw: &str) -> Result<(f64, f64), String> {
        let lower = raw.to_ascii_lowercase();
        let starts: Vec<usize> = lower.match_indices("static:").map(|(index, _)| index).collect();
        if starts.len() < 2 {
            return Err(format!("GNU Backgammon did not return both static Raccoon evaluations. Raw output:\n{raw}"));
        }
        let current_equity = Self::parse_no_double_equity(&raw[starts[0]..starts[1]])?;
        let raccoon_equity = Self::parse_no_double_equity(&raw[starts[1]..])?;
        Ok((current_equity, raccoon_equity))
    }

    /// Extracts the current-position equity from either a cube hint or an
    /// eval report. The latter is required when the opponent owns the cube:
    /// GNUbg then suppresses cube-action rows but still prints its static
    /// cubeful evaluation. The result is from the player-on-roll view.
    /// Reads the five standard game-outcome probabilities from GNUbg's
    /// static evaluation row. Probabilities are from the player-on-roll view.
    pub fn parse_static_probability_vector(raw: &str) -> Result<ProbabilityVector, String> {
        let line = raw
            .lines()
            .find(|line| line.trim_start().to_ascii_lowercase().starts_with("static:"))
            .ok_or_else(|| format!("GNU Backgammon output is missing a static probability row. Raw output:\n{raw}"))?;
        let values: Vec<f64> = line
            .split_once(':')
            .map(|(_, rest)| {
                rest.split_whitespace()
                    .take_while(|token| !token.starts_with('('))
                    .filter_map(|token| token.parse::<f64>().ok())
                    .collect()
            })
            .unwrap_or_default();
        if values.len() < 5 {
            return Err(format!("GNU Backgammon static row has fewer than five probabilities. Raw row: {line}"));
        }
        let probabilities = ProbabilityVector {
            p0_win: values[0],
            p1_win_gammon: values[1],
            p2_win_bg: values[2],
            p3_lose_gammon: values[3],
            p4_lose_bg: values[4],
        };
        probabilities.validate()?;
        Ok(probabilities)
    }

    /// Evaluates resignation probabilities from the supplied player-on-roll
    /// perspective. The caller must orient the position to the player whose
    /// win probabilities it needs before invoking this method.
    pub fn analyze_resignation_probabilities(
        &self,
        state: &MatchState,
        lookahead_rolls: u8,
    ) -> Result<ProbabilityVector, String> {
        let xgid = encode_xgid(state);
        let plies = lookahead_rolls.min(4);
        let script = format!(
            "set confirm new off\n\
             set evaluation cubedecision evaluation plies {plies}\n\
             set xgid {xgid}\n\
             eval",
            plies = plies,
            xgid = xgid,
        );
        let (raw_output, _) = self.run_cli_session(&script)?;
        Self::parse_static_probability_vector(&raw_output)
    }

    /// Runs the pre-roll resignation and cube checks in one GNUbg CLI session.
    /// The common path therefore starts GNUbg once instead of once for each decision.
    /// Each parsed result is independent: a malformed resignation row must not
    /// suppress a valid cube hint, or vice versa.
    pub fn analyze_ai_turn_pre_roll(
        &self,
        state: &MatchState,
        include_resignation: bool,
        include_cube: bool,
    ) -> Result<(Option<ProbabilityVector>, Option<CubeHintAnalysis>, Option<f64>), String> {
        if state.phase != crate::core::TurnPhase::NeedRollOrDouble || state.dice.is_some() {
            return Err("AI pre-roll analysis requires a no-dice NeedRollOrDouble position.".into());
        }

        let include_cube = include_cube && state.can_double();
        if !include_resignation && !include_cube {
            return Ok((None, None, None));
        }

        let beaver_enabled = include_cube
            && state.mode == crate::core::GameMode::MoneyGame
            && state.beaver
            && state.cube.value <= 16
            && state.cube.owner != Some(state.turn.opponent());

        let mut commands = vec![
            "set confirm new off".to_string(),
            "set evaluation cubedecision evaluation plies 0".to_string(),
            format!("set xgid {}", encode_xgid(state)),
        ];
        if include_resignation {
            commands.push("eval".into());
        }
        if include_cube {
            commands.push("hint".into());
        }
        if beaver_enabled {
            let mut beaver_state = state.clone();
            beaver_state.cube.value = state
                .cube
                .value
                .checked_mul(4)
                .ok_or("Beaver cube value overflowed.")?;
            beaver_state.cube.owner = Some(state.turn.opponent());
            beaver_state.cube.offered_by = None;
            commands.push(format!("set xgid {}", encode_xgid(&beaver_state)));
            commands.push("eval".into());
        }

        let (raw_output, elapsed_ms) = self.run_cli_session(&commands.join("\n"))?;

        let resignation = if include_resignation {
            Self::parse_static_probability_vector(&raw_output).ok()
        } else {
            None
        };

        let cube_hint = if include_cube {
            Self::parse_cube_hint_output(&raw_output).ok().map(|mut hint| {
                hint.lookahead_rolls = 0;
                hint.elapsed_ms = elapsed_ms;
                hint.engine_version = None;
                hint.raw_output = raw_output.clone();
                hint
            })
        } else {
            None
        };

        let beaver_take_equity = if beaver_enabled {
            raw_output
                .rfind("static:")
                .and_then(|index| Self::parse_no_double_equity(&raw_output[index..]).ok())
        } else {
            None
        };

        Ok((resignation, cube_hint, beaver_take_equity))
    }

    pub fn parse_no_double_equity(raw: &str) -> Result<f64, String> {
        for line in raw.lines() {
            let lower = line.to_ascii_lowercase();
            if ["proper cube action:", "correct cube action:", "best cube action:"]
                .iter()
                .any(|label| lower.contains(label))
            {
                continue;
            }
            if let Some(index) = lower.find("no double") {
                let rest = line[index + "no double".len()..]
                    .trim_start_matches(|ch: char| ch.is_whitespace() || ch == ':');
                if let Some(value) = rest.split_whitespace().find_map(|token| {
                    let number = token.trim_matches(|ch: char| {
                        !ch.is_ascii_digit() && ch != '+' && ch != '-' && ch != '.'
                    });
                    number.parse::<f64>().ok()
                }) {
                    if value.is_finite() {
                        return Ok(value);
                    }
                }
            }

            // The eval static row ends with cubeful equity; the preceding
            // parenthesized value is the cubeless equity.
            if lower.trim_start().starts_with("static:") {
                let values: Vec<f64> = line
                    .split_whitespace()
                    .filter_map(|token| {
                        let number = token.trim_matches(|ch: char| {
                            !ch.is_ascii_digit() && ch != '+' && ch != '-' && ch != '.'
                        });
                        number.parse::<f64>().ok()
                    })
                    .collect();
                if let Some(value) = values.last().copied().filter(|value| value.is_finite()) {
                    return Ok(value);
                }
            }
        }
        Err(format!("GNU Backgammon output is missing a valid current-position equity. Raw output:\n{raw}"))
    }

    /// Parses GNU Backgammon's native cube hint output. Equity values are from
    /// the player-on-roll perspective; the caller must invert comparisons for a taker.
    pub fn parse_cube_hint_output(raw: &str) -> Result<CubeHintAnalysis, String> {
        fn equity_after_label(line: &str, label: &str) -> Option<f64> {
            let lower = line.to_ascii_lowercase();
            let index = lower.find(&label.to_ascii_lowercase())?;
            let rest = line[index + label.len()..]
                .trim_start_matches(|ch: char| ch.is_whitespace() || ch == ':');
            rest.split_whitespace().find_map(|token| {
                let number = token.trim_matches(|ch: char| {
                    !ch.is_ascii_digit() && ch != '+' && ch != '-' && ch != '.'
                });
                number.parse::<f64>().ok()
            })
        }

        let mut no_double = None;
        let mut double_pass = None;
        let mut double_take = None;
        let mut proper_action = None;
        let mut reported_plies = None;

        for line in raw.lines() {
            let lower = line.to_ascii_lowercase();
            // GNUbg versions format this header in either order:
            // "Cubeless 2-ply equity" or "2-ply cubeless equity".
            // Extract the reported depth; never infer it from our request.
            let words = lower.split_whitespace().collect::<Vec<_>>();
            for (index, word) in words.iter().enumerate() {
                if *word == "cubeless" || *word == "cubeful" {
                    if let Some(value) = words
                        .get(index + 1)
                        .and_then(|token| token.strip_suffix("-ply"))
                        .and_then(|digits| digits.parse::<u8>().ok())
                    {
                        reported_plies = Some(value);
                        break;
                    }
                    if let Some(value) = index
                        .checked_sub(1)
                        .and_then(|previous| words.get(previous))
                        .and_then(|token| token.strip_suffix("-ply"))
                        .and_then(|digits| digits.parse::<u8>().ok())
                    {
                        reported_plies = Some(value);
                        break;
                    }
                }
            }
            let action_line = ["proper cube action:", "correct cube action:", "best cube action:"]
                .iter()
                .any(|label| lower.contains(label));
            // Action descriptions may repeat "No double" or "Double, take"
            // and include percentages; never parse those percentages as equities.
            if !action_line {
                if let Some(value) = equity_after_label(line, "No double") {
                    no_double = Some(value);
                }
                if let Some(value) = equity_after_label(line, "Double, pass") {
                    double_pass = Some(value);
                }
                if let Some(value) = equity_after_label(line, "Double, take") {
                    double_take = Some(value);
                }
            }

            for label in ["proper cube action:", "correct cube action:", "best cube action:"] {
                if let Some(index) = lower.find(label) {
                    let action = line[index + label.len()..].trim();
                    if !action.is_empty() {
                        proper_action = Some(action.to_string());
                    }
                    break;
                }
            }
        }

        let no_double_equity = no_double.ok_or_else(|| {
            format!("GNU Backgammon cube hint is missing the No double equity. Raw output:\n{raw}")
        })?;
        let double_pass_equity = double_pass.ok_or_else(|| {
            format!("GNU Backgammon cube hint is missing the Double, pass equity. Raw output:\n{raw}")
        })?;
        let double_take_equity = double_take.ok_or_else(|| {
            format!("GNU Backgammon cube hint is missing the Double, take equity. Raw output:\n{raw}")
        })?;

        if [no_double_equity, double_pass_equity, double_take_equity]
            .iter()
            .any(|value| !value.is_finite())
        {
            return Err("GNU Backgammon returned a non-finite cube equity.".into());
        }

        Ok(CubeHintAnalysis {
            no_double_equity,
            double_pass_equity,
            double_take_equity,
            proper_cube_action: proper_action,
            lookahead_rolls: reported_plies.unwrap_or(0),
            elapsed_ms: 0,
            engine_version: None,
            raw_output: String::new(),
        })
    }

    /// Parses real GNU Backgammon `hint` stdout lines into validated `RankedMoveEval` entries.
    /// Rejects incomplete or malformed probability lines rather than guessing.
    pub fn parse_hint_output(raw: &str) -> Result<Vec<RankedMoveEval>, String> {
        let lines: Vec<&str> = raw.lines().collect();
        let mut results = Vec::new();
        let mut i = 0;

        while i < lines.len() {
            let line = lines[i].trim();
            // Match header like: "1. Cubeful 0-ply   8/5 6/5                      Eq.:  +0.114"
            // or "2. Cubeful 2-ply   13/9 24/23                   Eq.:  +0.085 ( -0.029)"
            if let Some((rank, depth_label, move_notation, engine_equity, equity_diff)) =
                Self::parse_hint_header(line)
            {
                // Look ahead for the probability line: "0.542  0.142  0.008 - 0.458  0.051  0.003"
                let mut probs_opt = None;
                for j in (i + 1)..=(i + 3).min(lines.len().saturating_sub(1)) {
                    if let Some(p) = Self::parse_prob_line(lines[j].trim()) {
                        probs_opt = Some(p);
                        break;
                    }
                }
                let probabilities = probs_opt.ok_or_else(|| {
                    format!(
                        "Malformed GNU Backgammon output: missing probability vector for move '{}'.",
                        move_notation
                    )
                })?;
                probabilities.validate()?;

                let equity_kind = if depth_label.starts_with("Cubeless") {
                    "Cubeless".to_string()
                } else {
                    "Cubeful".to_string()
                };

                results.push(RankedMoveEval {
                    rank,
                    move_notation,
                    steps: None,
                    probabilities,
                    equity_kind,
                    engine_equity,
                    equity_diff,
                    cubeless_equity: probabilities.cubeless_money_equity(),
                    depth_label,
                });
            }
            i += 1;
        }

        Ok(results)
    }

    fn parse_hint_header(line: &str) -> Option<(usize, String, String, f64, Option<f64>)> {
        let dot_pos = line.find(". ")?;
        let rank: usize = line[..dot_pos].trim().parse().ok()?;
        let rest = line[dot_pos + 2..].trim();

        let eq_marker = "Eq.:";
        let eq_idx = rest.find(eq_marker)?;
        let left = rest[..eq_idx].trim();
        let right = rest[eq_idx + eq_marker.len()..].trim();

        // `left` looks like "Cubeful 0-ply   8/5 6/5" or "Cubeless 2-ply  24/21"
        let mut left_tokens = left.split_whitespace();
        let cube_mode = left_tokens.next()?;
        let ply_str = left_tokens.next()?;
        let depth_label = format!("{} {}", cube_mode, ply_str);
        let move_notation: String = left_tokens.collect::<Vec<_>>().join(" ");
        if move_notation.is_empty() {
            return None;
        }

        // `right` looks like "+0.114" or "+0.085 ( -0.029)" or "-0.120 (-0.015)"
        let (eq_str, diff_opt) = if let Some(paren_start) = right.find('(') {
            let eq_part = right[..paren_start].trim();
            let paren_end = right.find(')')?;
            let diff_part = right[paren_start + 1..paren_end].trim();
            (eq_part, diff_part.parse::<f64>().ok())
        } else {
            (right.split_whitespace().next()?, None)
        };

        let engine_equity: f64 = eq_str.parse().ok()?;
        Some((rank, depth_label, move_notation, engine_equity, diff_opt))
    }

    fn parse_prob_line(line: &str) -> Option<ProbabilityVector> {
        // Expected format: "0.542  0.142  0.008 - 0.458  0.051  0.003"
        let parts: Vec<&str> = line.split('-').collect();
        if parts.len() != 2 {
            return None;
        }
        let win_nums: Vec<f64> = parts[0]
            .split_whitespace()
            .filter_map(|s| s.parse::<f64>().ok())
            .collect();
        let lose_nums: Vec<f64> = parts[1]
            .split_whitespace()
            .filter_map(|s| s.parse::<f64>().ok())
            .collect();

        if win_nums.len() != 3 || lose_nums.len() != 3 {
            return None;
        }

        Some(ProbabilityVector {
            p0_win: win_nums[0],
            p1_win_gammon: win_nums[1],
            p2_win_bg: win_nums[2],
            p3_lose_gammon: lose_nums[1],
            p4_lose_bg: lose_nums[2],
        })
    }
}

fn parse_gnubg_endpoint(token: &str) -> Option<u8> {
    if token.eq_ignore_ascii_case("bar") {
        Some(25)
    } else if token.eq_ignore_ascii_case("off") {
        Some(0)
    } else {
        token.parse::<u8>().ok().filter(|&p| (1..=24).contains(&p))
    }
}

fn parse_gnubg_tokens(notation: &str) -> Option<Vec<(u8, u8)>> {
    let mut pairs = Vec::new();
    for raw_tok in notation.split_whitespace() {
        let tok = raw_tok.trim_end_matches('*');
        let (base, count) = if let Some(paren_idx) = tok.find('(') {
            let end_idx = tok.find(')')?;
            let cnt = tok[paren_idx + 1..end_idx].parse::<usize>().ok()?;
            (&tok[..paren_idx], cnt)
        } else {
            (tok, 1usize)
        };
        let mut parts = base.split('/');
        let from_str = parts.next()?.trim_end_matches('*');
        let to_str = parts.next()?.trim_end_matches('*');
        if parts.next().is_some() {
            return None;
        }
        let from = parse_gnubg_endpoint(from_str)?;
        let to = parse_gnubg_endpoint(to_str)?;
        for _ in 0..count {
            pairs.push((from, to));
        }
    }
    if pairs.is_empty() {
        None
    } else {
        Some(pairs)
    }
}

/// Resolves a GNU Backgammon move notation (e.g., `8/5 6/5`, `24/20(2)`, `bar/22 13/11*`, `24/18`)
/// to a concrete legal `Vec<CheckerStep>` on `board` without fragile string matching.
pub fn resolve_gnubg_notation_steps(
    board: &Board,
    turn: Player,
    dice: DiceRoll,
    notation: &str,
) -> Option<Vec<CheckerStep>> {
    let parsed_pairs = parse_gnubg_tokens(notation)?;
    let mut target_pairs = parsed_pairs.clone();
    target_pairs.sort_unstable();

    let legal = generate_legal_moves(board, turn, dice);

    // 1. Exact multiset match on `(from, to)` steps (order-independent)
    for m in &legal {
        if m.steps.len() == target_pairs.len() {
            let mut legal_pairs: Vec<(u8, u8)> = m.steps.iter().map(|s| (s.from, s.to)).collect();
            legal_pairs.sort_unstable();
            if legal_pairs == target_pairs {
                return Some(m.steps.clone());
            }
        }
    }

    // 2. Fallback for combined multi-die checker moves (e.g., `24/18` for 4-2):
    // simulate the net checker displacement and match by resulting `Board`.
    let mut sim = board.clone();
    let p_idx = turn.index();
    let opp_idx = turn.opponent().index();
    for &(from, to) in &parsed_pairs {
        if from == 25 {
            if sim.bar[p_idx] == 0 {
                return None;
            }
            sim.bar[p_idx] -= 1;
        } else {
            let cur = sim.relative_at(turn, from);
            if cur <= 0 {
                return None;
            }
            sim.set_relative_at(turn, from, cur - 1);
        }

        if to == 0 {
            sim.off[p_idx] += 1;
        } else {
            let dst = sim.relative_at(turn, to);
            if dst <= -2 {
                return None;
            }
            if dst == -1 {
                sim.set_relative_at(turn, to, 1);
                sim.bar[opp_idx] += 1;
            } else {
                sim.set_relative_at(turn, to, dst + 1);
            }
        }
    }

    legal
        .into_iter()
        .find(|m| m.resulting_board == sim)
        .map(|m| m.steps)
}

impl BackgammonEngine for GnuBgAdapter {
    fn id(&self) -> &'static str {
        "gnubg-cli"
    }

    fn info(&self) -> EngineInfo {
        GnuBgAdapter::info(self)
    }

    fn analyze_hint(
        &self,
        state: &MatchState,
        lookahead_rolls: u8,
        max_moves: usize,
    ) -> Result<HintAnalysisResult, String> {
        GnuBgAdapter::analyze_hint(self, state, lookahead_rolls, max_moves)
    }

    fn pick_best_move(&self, state: &MatchState) -> Option<Vec<CheckerStep>> {
        if !self.info().capabilities.is_ready {
            return None;
        }
        self.analyze_hint(state, 0, 1)
            .ok()
            .and_then(|hint| hint.moves.into_iter().next().and_then(|m| m.steps))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::core::{DiceRoll, GameMode, TurnPhase};

    #[test]
    fn invalid_configured_executable_does_not_block_auto_detection() {
        let adapter = GnuBgAdapter::new(Some("__missing_or_invalid_gnubg_for_test__".into()));
        assert_eq!(adapter.get_path(), GnuBgAdapter::auto_detect_path());
        assert!(!adapter.info().capabilities.is_ready || adapter.detect_version().is_ok());
    }

    #[test]
    fn configured_executable_must_respond_to_version_probe() {
        assert!(!GnuBgAdapter::executable_responds("__missing_gnubg_for_test__"));
    }

    #[test]
    fn cube_hint_parser_reads_all_three_cubeful_equities_and_action() {
        let raw = "Cubeless 2-ply equity: +0.089 (Money: +0.087)\n\
Cubeful equities:\n\
1. No double +0.123\n\
2. Double, pass +1.000 (+0.877)\n\
3. Double, take -0.157 (-0.280)\n\
Proper cube action: No double, take (24.2%)";
        let parsed = GnuBgAdapter::parse_cube_hint_output(raw).unwrap();
        assert!((parsed.no_double_equity - 0.123).abs() < 0.0001);
        assert!((parsed.double_pass_equity - 1.0).abs() < 0.0001);
        assert!((parsed.double_take_equity + 0.157).abs() < 0.0001);
        assert_eq!(parsed.lookahead_rolls, 2, "depth must come from GNUbg output, not the requested setting");
        assert_eq!(parsed.proper_cube_action.as_deref(), Some("No double, take (24.2%)"));
    }

    #[test]
    fn cube_hint_parser_reads_depth_before_cubeless_label() {
        let raw = "2-ply cubeless equity +0.076\nCubeful equities:\n1. No double +0.105\n2. Double, pass +1.000 (+0.895)\n3. Double, take -0.171 (-0.276)\nProper cube action: No double, take (23.6%)";

        let parsed = GnuBgAdapter::parse_cube_hint_output(raw)
            .expect("GNUbg's alternate depth header should parse");

        assert_eq!(parsed.lookahead_rolls, 2);
        assert!((parsed.no_double_equity - 0.105).abs() < 0.0001);
        assert!((parsed.double_pass_equity - 1.0).abs() < 0.0001);
        assert!((parsed.double_take_equity + 0.171).abs() < 0.0001);
    }

    #[test]
    fn no_double_parser_accepts_a_single_equity_for_owned_cube_positions() {
        let raw = "Cubeful equities:\n1. No double : -1.375\nProper cube action: No double";
        assert!((GnuBgAdapter::parse_no_double_equity(raw).unwrap() + 1.375).abs() < 1e-9);
        assert!(GnuBgAdapter::parse_no_double_equity("Proper cube action: No double").is_err());
    }

    #[test]
    fn no_double_parser_reads_static_cubeful_equity_when_cube_is_unavailable() {
        let raw = "static: 0.456 0.244 0.014 0.318 0.019 (-0.168 (-0.219))";
        assert!((GnuBgAdapter::parse_no_double_equity(raw).unwrap() + 0.219).abs() < 1e-9);
    }

    #[test]
    fn cube_hint_parser_rejects_incomplete_equity_output() {
        let error = GnuBgAdapter::parse_cube_hint_output(
            "Cubeful equities:\nNo double : +0.2\nDouble, pass : +1.0"
        )
        .unwrap_err();
        assert!(error.contains("Double, take"));
    }

    #[test]
    fn test_background_command_executes_with_piped_stdio_silently() {
        #[cfg(windows)]
        {
            assert_eq!(CREATE_NO_WINDOW, 0x0800_0000);
            let out = build_background_command("cmd")
                .args(["/C", "echo", "bg-silent-ok"])
                .stdout(Stdio::piped())
                .stderr(Stdio::piped())
                .output()
                .expect("cmd /C echo should execute with CREATE_NO_WINDOW");
            assert!(out.status.success());
            assert!(String::from_utf8_lossy(&out.stdout).contains("bg-silent-ok"));
        }
        #[cfg(not(windows))]
        {
            let out = build_background_command("sh")
                .args(["-c", "echo bg-silent-ok"])
                .stdout(Stdio::piped())
                .stderr(Stdio::piped())
                .output()
                .expect("sh -c echo should execute");
            assert!(out.status.success());
            assert!(String::from_utf8_lossy(&out.stdout).contains("bg-silent-ok"));
        }
    }

    #[test]
    fn test_bundled_gnubg_cli_performs_real_offline_analysis_when_staged() {
        let Some(executable) = std::env::var_os("GNUBG_TEST_EXECUTABLE") else {
            return;
        };
        let executable = std::path::PathBuf::from(executable);
        assert!(executable.is_file(), "staged GNUbg CLI is missing: {}", executable.display());

        let adapter = GnuBgAdapter::new(Some(executable.to_string_lossy().into_owned()));
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(DiceRoll::new(6, 2).unwrap());

        let analysis = adapter
            .analyze_hint(&state, 0, 5)
            .expect("bundled Windows GNUbg CLI should analyze the opening position offline");
        assert!(!analysis.moves.is_empty(), "GNUbg returned no evaluated moves");
        assert!(
            analysis.moves.iter().all(|movement| movement.steps.is_some()),
            "GNUbg candidates must resolve to legal board moves"
        );

        let mut cube_state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        cube_state.phase = TurnPhase::NeedRollOrDouble;
        cube_state.dice = None;
        let cube_analysis = adapter
            .analyze_cube_hint(&cube_state, 0)
            .expect("bundled GNUbg CLI should return native cube-decision equities");
        assert!(cube_analysis.no_double_equity.is_finite());
        assert!(cube_analysis.double_pass_equity.is_finite());
        assert!(cube_analysis.double_take_equity.is_finite());
        assert!(cube_analysis.raw_output.contains("No double"));
        assert!(cube_analysis.raw_output.contains("Double, take"));

        let mut match_state = MatchState::new(GameMode::MatchPlay, 7, false, false);
        match_state.phase = TurnPhase::NeedRollOrDouble;
        match_state.score = [3, 5];
        let match_cube = adapter
            .analyze_cube_hint(&match_state, 0)
            .expect("GNUbg should evaluate match-play cube decisions with the recorded score");
        assert!(match_cube.no_double_equity.is_finite());
        assert!(match_cube.raw_output.contains("Double, pass"));

        // Beaver response: the original doubler is on roll, but the
        // beaverer owns the four-times cube. GNUbg must still return the
        // current no-double equity even though an ordinary double is barred.
        let mut beaver_response = MatchState::new(GameMode::MoneyGame, 0, false, true);
        beaver_response.phase = TurnPhase::NeedRollOrDouble;
        beaver_response.turn = Player::White;
        beaver_response.cube.value = 4;
        beaver_response.cube.owner = Some(Player::Black);
        let beaver_equity = adapter
            .analyze_no_double_equity(&beaver_response, 0)
            .expect("GNUbg should evaluate the original doubler's equity against a pending Beaver");
        assert!(beaver_equity.is_finite());

        // Combined analysis starts from the original pre-double position.
        // The adapter constructs the nested four-times cube position itself.
        let mut pre_beaver_cube = MatchState::new(GameMode::MoneyGame, 0, false, true);
        pre_beaver_cube.phase = TurnPhase::NeedRollOrDouble;
        pre_beaver_cube.turn = Player::White;
        let (combined_cube, combined_beaver_equity) = adapter
            .analyze_cube_hint_with_beaver(&pre_beaver_cube, 0)
            .expect("GNUbg should return ordinary cube and nested Beaver equities in one CLI session");
        assert!(combined_cube.no_double_equity.is_finite());
        assert!(combined_cube.double_pass_equity.is_finite());
        assert!(combined_cube.double_take_equity.is_finite());
        assert!(combined_beaver_equity.is_finite());

        // Repeat at a non-unit original cube value and compare the combined
        // second-section parse with a standalone evaluation of the exact
        // four-times cube state. This guards the Beaver scaling/ownership path.
        pre_beaver_cube.cube.value = 2;
        let (scaled_cube, scaled_beaver_equity) = adapter
            .analyze_cube_hint_with_beaver(&pre_beaver_cube, 0)
            .expect("GNUbg should analyze Beaver responses when the original cube is already turned");
        let mut expected_beaver_state = pre_beaver_cube.clone();
        expected_beaver_state.cube.value = 8;
        expected_beaver_state.cube.owner = Some(Player::Black);
        let standalone_beaver_equity = adapter
            .analyze_no_double_equity(&expected_beaver_state, 0)
            .expect("GNUbg should evaluate the matching eight-times cube state");
        assert!(scaled_cube.double_take_equity.is_finite());
        assert!((scaled_beaver_equity - standalone_beaver_equity).abs() < 1e-6);

        // Raccoon is an immediate 8x cube state, not another pending
        // Take/Drop decision. Compare both values against standalone evals.
        let mut after_beaver = MatchState::new(GameMode::MoneyGame, 0, false, true);
        after_beaver.phase = TurnPhase::NeedRollOrDouble;
        after_beaver.offer_double().unwrap();
        after_beaver.respond_double(true, true).unwrap();
        let (continue_equity, raccoon_equity) = adapter
            .analyze_raccoon_equities(&after_beaver, 0)
            .expect("GNUbg should compare the 4x continuation with immediate 8x Raccoon");
        let standalone_continue = adapter
            .analyze_no_double_equity(&after_beaver, 0)
            .expect("GNUbg should evaluate the 4x continuation position");
        let mut expected_raccoon = after_beaver.clone();
        expected_raccoon.cube.value = 8;
        expected_raccoon.cube.owner = Some(Player::White);
        expected_raccoon.cube.offered_by = None;
        expected_raccoon.beaver = false;
        expected_raccoon.raccoon = false;
        let standalone_raccoon = adapter
            .analyze_no_double_equity(&expected_raccoon, 0)
            .expect("GNUbg should evaluate the exact 8x Raccoon position");
        assert!(continue_equity.is_finite() && raccoon_equity.is_finite());
        assert!((continue_equity - standalone_continue).abs() < 1e-6);
        assert!((raccoon_equity - standalone_raccoon).abs() < 1e-6);
    }

    #[test]
    fn combined_beaver_analysis_rejects_a_cube_owned_by_the_opponent() {
        let adapter = GnuBgAdapter::new(None);
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.turn = Player::White;
        state.cube.value = 4;
        state.cube.owner = Some(Player::Black);

        let error = adapter.analyze_cube_hint_with_beaver(&state, 0).unwrap_err();
        assert!(error.contains("cube available to the player on roll"));
    }

    #[test]
    fn combined_beaver_analysis_rejects_a_four_times_cube_above_the_configured_limit() {
        let adapter = GnuBgAdapter::new(None);
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.cube_limit = 2;
        state.cube.value = 1;

        let error = adapter.analyze_cube_hint_with_beaver(&state, 0).unwrap_err();
        assert!(error.contains("Beaver-enabled money-game cube decision"));
    }

    #[test]
    fn combined_cube_and_beaver_output_is_split_into_its_two_equity_sections() {
        let raw = "Cubeful equities:\n1. No double +0.10\n2. Double, pass +1.00\n3. Double, take -0.20\nProper cube action: Double, take\nCubeful equities:\n1. No double -1.50\nProper cube action: No double";
        let marker = "Cubeful equities:";
        let second = raw.match_indices(marker).nth(1).unwrap().0;
        let cube = GnuBgAdapter::parse_cube_hint_output(&raw[..second]).unwrap();
        let beaver = GnuBgAdapter::parse_no_double_equity(&raw[second..]).unwrap();
        assert!((cube.no_double_equity - 0.10).abs() < 1e-9);
        assert!((cube.double_pass_equity - 1.0).abs() < 1e-9);
        assert!((cube.double_take_equity + 0.20).abs() < 1e-9);
        assert!((beaver + 1.50).abs() < 1e-9);
    }

    #[test]
    fn idle_cancel_does_not_poison_the_next_analysis_but_active_cancel_is_preserved() {
        let adapter = GnuBgAdapter::new(Some("__nonexistent_gnubg_binary_for_test__".into()));

        // UI may issue cancel while no process exists (e.g. starting a new match).
        adapter.cancel_active();
        assert!(!adapter.cancel_requested.load(Ordering::SeqCst));

        adapter.is_busy.store(true, Ordering::SeqCst);
        adapter.cancel_active();
        assert!(adapter.cancel_requested.load(Ordering::SeqCst), "active analysis cancellation must be preserved");
        adapter.is_busy.store(false, Ordering::SeqCst);

        adapter.prepare_analysis().expect("idle adapter should prepare a fresh request");
        assert!(!adapter.cancel_requested.load(Ordering::SeqCst));
    }

    #[test]
    fn test_gnubg_unavailable_falls_back_cleanly() {
        // Keep this test deterministic even when CI deliberately installs a real
        // GNUbg executable for the integration suite. The separate auto-detect
        // test covers the system fallback path.
        let adapter = GnuBgAdapter::new_with_auto_detect(
            Some("__nonexistent_gnubg_binary_for_test__".into()),
            || None,
        );
        let info = adapter.info();
        assert!(!info.capabilities.is_ready);

        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(DiceRoll::new(3, 1).unwrap());

        assert!(adapter.analyze_hint(&state, 0, 5).is_err());
        assert!(BackgammonEngine::pick_best_move(&adapter, &state).is_none());
    }
}


#[cfg(test)]
mod resignation_probability_tests {
    use super::*;

    #[test]
    fn parses_gnubg_static_probability_row() {
        let parsed = GnuBgAdapter::parse_static_probability_vector(
            "Static: 0.600 0.100 0.020 0.300 0.050 (cubeless)",
        ).unwrap();
        assert!((parsed.p0_win - 0.6).abs() < 1e-9);
        assert!((parsed.p3_lose_gammon - 0.3).abs() < 1e-9);
    }

    #[test]
    fn rejects_missing_or_invalid_static_probability_rows() {
        assert!(GnuBgAdapter::parse_static_probability_vector("No static evaluation").is_err());
        assert!(GnuBgAdapter::parse_static_probability_vector(
            "static: 0.4 0.1 0.2 0.5 0.6"
        ).is_err());
    }
}


#[cfg(test)]
mod raccoon_static_equity_parser_tests {
    use super::*;

    #[test]
    fn parses_current_and_immediate_8x_static_equities() {
        let raw = "static: 0.60 0.10 0.02 0.20 0.03 (0.01) 0.012\nstatic: 0.65 0.12 0.03 0.16 0.02 (0.02) 0.027";
        let (current, raccoon) = GnuBgAdapter::parse_two_static_equities(raw).unwrap();
        assert!((current - 0.012).abs() < 1e-9);
        assert!((raccoon - 0.027).abs() < 1e-9);
        assert!(GnuBgAdapter::parse_two_static_equities("static: 0.01").is_err());
    }
}
