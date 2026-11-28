export type Player = "White" | "Black";

export type GameMode = "FreePlay" | "MatchPlay" | "MoneyGame";

export type TurnPhase =
  | "NeedRollOrDouble"
  | "CubeOffered"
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

export interface CubeState {
  value: number;
  owner: Player | null;
  offered_by: Player | null;
}

export interface TurnRecord {
  game_number: number;
  turn_index: number;
  player: Player;
  action_type: string;
  dice: DiceRoll | null;
  steps: CheckerStep[];
  board_after: Board;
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
}

export interface MatchSnapshot {
  state: MatchState;
  xgid: string;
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
