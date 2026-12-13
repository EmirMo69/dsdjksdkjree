export type Player = "White" | "Black";

export type GameMode = "FreePlay" | "MatchPlay" | "MoneyGame";

export type TurnPhase =
  | "OpeningRoll"
  | "NeedRollOrDouble"
  | "CubeOffered"
  | "BeaverOffered"
  | "ResignationOffered"
  | "NeedMove"
  | "GameOver"
  | "MatchOver";

export interface DiceRoll {
  d1: number;
  d2: number;
}

export interface CheckerStep {
  from: number; // 25 = bar, 1..24 = player-relative point
  to: number;   // 1..24 = player-relative point, 0 = bear off
  hit: boolean;
}

export interface Board {
  points: number[]; // length 24, positive = White, negative = Black
  bar: [number, number]; // [White, Black]
  off: [number, number]; // [White, Black]
}

export interface MoveSequence {
  steps: CheckerStep[];
  resulting_board: Board;
}

// Resignation choices offered by the player whose turn is active.
export type ResignationLevel = "Single" | "Gammon" | "Backgammon" | "Match";

// Pending resignation offer; only the opponent may accept or decline it.
export interface ResignationOffer {
  offered_by: Player;
  level: ResignationLevel;
  resume_phase: TurnPhase;
}

export interface CubeState {
  value: number;
  owner: Player | null;
  offered_by: Player | null;
}

export interface CubeDecisionContext {
  mode: GameMode;
  target_score: number;
  score: [number, number];
  is_crawford: boolean;
  jacoby: boolean;
  beaver: boolean;
  cube: CubeState;
}

export interface TurnRecord {
  game_number: number;
  turn_index: number;
  player: Player;
  action_type: string;
  /** Resignation scope on offer and response records; absent on legacy records. */
  resignation_level?: ResignationLevel | null;
  dice: DiceRoll | null;
  steps: CheckerStep[];
  /** Exact board before the action; absent on legacy saved match records. */
  board_before?: Board | null;
  /** Exact cube and match context before the action; absent on legacy saved records. */
  cube_context_before?: CubeDecisionContext | null;
  board_after: Board;
}

export type ClockMode = "disabled" | "wbgf" | "bronstein" | "fischer" | "custom";
export type TimeoutRule = "forfeit_match" | "lose_game" | "penalty_points";
export interface ClockConfig {
  mode: ClockMode; base_time_seconds: number; reserve_per_point_seconds: number;
  delay_seconds: number; increment_seconds: number; reset_each_game: boolean;
  timeout_rule: TimeoutRule; timeout_penalty_points: number;
}
export interface ClockState {
  config: ClockConfig; remaining_ms: [number, number]; initial_time_ms: number;
  delay_remaining_ms: number; turn_elapsed_ms: number; last_persist_ms: number;
  active_player: Player; running: boolean; last_tick_ms: number; paused: boolean; timed_out_by: Player | null;
}

export interface MatchState {
  id: string;
  mode: GameMode;
  target_score: number;
  score: [number, number];
  is_crawford: boolean;
  crawford_used: boolean;
  jacoby: boolean;
  beaver: boolean;
  turn: Player;
  phase: TurnPhase;
  dice: DiceRoll | null;
  board: Board;
  cube: CubeState;
  game_number: number;
  turn_index: number;
  move_history: TurnRecord[];
  last_game_winner: [Player, string, number] | null;
  resignation_offer: ResignationOffer | null;
  clock?: ClockState;
  cube_disabled_for_game?: boolean;
}

export interface MatchSnapshot {
  state: MatchState;
  xgid: string;
  ogid?: string;
  pip_white: number;
  pip_black: number;
  can_double: boolean;
  legal_moves: MoveSequence[];
}

export interface SavedMatchSummary {
  id: string;
  mode: string;
  target_score: number;
  score_white: number;
  score_black: number;
  game_number: number;
  updated_at: string;
}

export interface ProbabilityVector {
  p0_win: number;
  p1_win_gammon: number;
  p2_win_bg: number;
  p3_lose_gammon: number;
  p4_lose_bg: number;
}

export type EngineKind = "auto" | "gnubg" | "heuristic" | "hedgehog";

export interface GameSummary {
  total_decisions: number;
  checker_decisions: number;
  cube_decisions: number;
  total_error_emg: number;
  checker_error_emg: number;
  cube_error_emg: number;
  provisional_pr: number | null;
  checker_pr: number | null;
  cube_pr: number | null;
  inaccuracies: number;
  mistakes: number;
  blunders: number;
  decisions: Array<{
    turn_index: number;
    player: Player;
    is_cube_decision: boolean;
    is_forced: boolean;
    best_move: string;
    best_steps?: CheckerStep[] | null;
    explanation_fa?: string;
    played_move: string;
    best_equity: number;
    played_equity: number;
    equity_loss_emg: number;
    error_class: "None" | "Inaccuracy" | "Mistake" | "Blunder";
  }>;
  note: string;
}

export interface EngineCapabilities {
  engine_id: string;
  display_name: string;
  version: string | null;
  integration_kind: string;
  max_lookahead_rolls: number;
  supports_rollout: boolean;
  supports_bearoff_db: boolean;
  is_ready: boolean;
}

export interface EngineInfo {
  capabilities: EngineCapabilities;
  executable_path: string | null;
  notes: string;
}

export interface RankedMoveEval {
  rank: number;
  move_notation: string;
  steps?: CheckerStep[] | null;
  probabilities: ProbabilityVector;
  equity_kind: string; // "Cubeful" | "Cubeless" | "MWC" | "Heuristic"
  engine_equity: number;
  equity_diff: number | null;
  cubeless_equity: number;
  mwc?: number | null;
  cubeless_mwc?: number | null;
  depth_label: string;
}

export interface HintAnalysisResult {
  engine_id: string;
  engine_version: string | null;
  lookahead_rolls: number;
  native_ply_label: string;
  elapsed_ms: number;
  moves: RankedMoveEval[];
  raw_output: string;
}

export interface MoveDecisionEvaluation {
  match_id: string;
  game_number: number;
  turn_index: number;
  player: Player;
  engine_id: string;
  depth_label: string;
  played_move: string;
  best_move: string;
  played_equity: number;
  best_equity: number;
  equity_loss: number;
  error_loss_emg?: number;
  best_steps?: CheckerStep[] | null;
  score_label: string;
  error_class: string;
  explanation_fa: string;
}

export interface CubeResponseAdvice {
  recommended_action: "Take" | "Pass" | "Beaver" | string;
  take_equity: number;
  pass_equity: number;
  beaver_equity: number | null;
  equity_loss_emg: number;
  match_mwc_before: number | null;
  match_mwc_after_take: number | null;
  match_mwc_after_pass: number | null;
  match_mwc_status: string | null;
  match_mwc_met: string | null;
  explanation_fa: string;
  lookahead_rolls: number;
  elapsed_ms: number;
  engine_version: string | null;
}

export interface CubeResponseMatchMwc {
  before: number;
  after_pass: number;
  status: string;
  met: string;
}

export interface CubeOfferAdvice {
  recommended_action: "Double" | "No double" | string;
  no_double_equity: number | null;
  double_take_equity: number | null;
  double_pass_equity: number | null;
  no_double_norm_eq: number | null;
  double_take_norm_eq: number | null;
  double_pass_norm_eq: number | null;
  beaver_take_equity: number | null;
  beaver_drop_equity: number | null;
  equity_loss_if_double: number | null;
  equity_loss_if_no_double: number | null;
  primary_unit: "MWC" | "EMG";
  grade_unit: "MWC" | "EMG";
  explanation_fa: string;
  lookahead_rolls: number;
  elapsed_ms: number | null;
  engine_version: string | null;
  decision_match_id?: string;
  decision_game_number?: number;
  decision_turn_index?: number;
  decision_player?: Player;
  position_key?: string;
}

export interface MatchMwcInfo {
  met_name: string;
  status: string;
  source_note: string;
  mwc_white: number | null;
  mwc_black: number | null;
  is_post_crawford: boolean;
}

export type RolloutProfile = "NativeFast" | "NativeStandard" | "NativeDeep" | "Custom";

export interface RolloutResult {
  policy_name: string;
  cubeful_supported: boolean;
  completed_trials: number;
  unfinished_games: number;
  mean_equity: number;
  std_dev: number;
  ci_95_half_width: number;
  ci_95_full_width: number;
  ci_status: string;
  win_rate: number;
  gammon_rate: number;
  backgammon_rate: number;
  variance_reduction_applied: boolean;
  stratified_sampling_applied: boolean;
  stopped_reason: string;
}

export interface ResumePromptInfo {
  mode: string;
  target_score: number;
  score_white: number;
  score_black: number;
  game_number: number;
  turn: Player;
  vs_computer: boolean;
  updated_at: string;
}

export interface ResumeGamePayload {
  snapshot: MatchSnapshot;
  pending_steps: CheckerStep[];
  dice_swapped: boolean;
  vs_computer: boolean;
}
