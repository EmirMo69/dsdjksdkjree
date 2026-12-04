use super::ResignationLevel;

/// XG2 refuses a single-game resignation if its chance to win a gammon is
/// at least 0.1%. This threshold is documented in the XG2 help manual.
pub const XG2_SINGLE_RESIGN_GAMMON_WIN_THRESHOLD: f64 = 0.001;

/// XG2 offers a resignation only for a sure loss. If a gammon cannot change
/// the match result, it offers a gammon resignation when the chance of
/// losing a gammon is at least 5%; otherwise it offers a single resignation.
/// The manual does not specify an automatic backgammon-offer threshold.
pub const XG2_MEANINGLESS_GAMMON_LOSS_THRESHOLD: f64 = 0.05;

fn valid_probability(value: f64) -> bool {
    value.is_finite() && (0.0..=1.0).contains(&value)
}

/// Returns the documented XG2-style response to an opponent's resignation.
///
/// `accept_would_win_match` is evaluated with the current score, cube value,
/// Jacoby rule, and offered resignation level. Probabilities are from the
/// responder/computer's perspective.
pub fn should_accept_xg2_resignation(
    level: ResignationLevel,
    accept_would_win_match: bool,
    responder_gammon_win_probability: f64,
) -> Result<bool, String> {
    if !valid_probability(responder_gammon_win_probability) {
        return Err("Resignation probability must be finite and between 0 and 1.".into());
    }
    if accept_would_win_match {
        return Ok(true);
    }
    if level == ResignationLevel::Single {
        return Ok(responder_gammon_win_probability < XG2_SINGLE_RESIGN_GAMMON_WIN_THRESHOLD);
    }
    Ok(true)
}

/// Chooses the documented XG2-style resignation level for the computer.
/// A sure loss is required. Gammon is offered only when it is meaningless
/// to the match result and its probability is at least 5%.
pub fn choose_xg2_resignation_level(
    computer_win_probability: f64,
    gammon_is_meaningless: bool,
    computer_gammon_loss_probability: f64,
) -> Result<Option<ResignationLevel>, String> {
    if !valid_probability(computer_win_probability)
        || !valid_probability(computer_gammon_loss_probability)
    {
        return Err("Resignation probabilities must be finite and between 0 and 1.".into());
    }
    if computer_win_probability > 0.0 {
        return Ok(None);
    }
    if gammon_is_meaningless
        && computer_gammon_loss_probability >= XG2_MEANINGLESS_GAMMON_LOSS_THRESHOLD
    {
        return Ok(Some(ResignationLevel::Gammon));
    }
    Ok(Some(ResignationLevel::Single))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn single_resignation_is_rejected_at_exactly_point_one_percent_gammon_chance() {
        assert_eq!(
            should_accept_xg2_resignation(ResignationLevel::Single, false, 0.001).unwrap(),
            false
        );
        assert_eq!(
            should_accept_xg2_resignation(ResignationLevel::Single, false, 0.0009).unwrap(),
            true
        );
    }

    #[test]
    fn match_winning_resignation_is_always_accepted() {
        assert!(should_accept_xg2_resignation(ResignationLevel::Single, true, 0.75).unwrap());
        assert!(should_accept_xg2_resignation(ResignationLevel::Gammon, true, 0.75).unwrap());
        assert!(should_accept_xg2_resignation(ResignationLevel::Backgammon, true, 0.75).unwrap());
    }

    #[test]
    fn gammon_and_backgammon_offers_are_accepted_by_documented_xg2_policy() {
        assert!(should_accept_xg2_resignation(ResignationLevel::Gammon, false, 0.75).unwrap());
        assert!(should_accept_xg2_resignation(ResignationLevel::Backgammon, false, 0.75).unwrap());
    }

    #[test]
    fn computer_only_resigns_a_sure_loss() {
        assert_eq!(choose_xg2_resignation_level(0.0001, false, 0.8).unwrap(), None);
        assert_eq!(
            choose_xg2_resignation_level(0.0, false, 0.8).unwrap(),
            Some(ResignationLevel::Single)
        );
    }

    #[test]
    fn meaningless_gammon_uses_five_percent_threshold() {
        assert_eq!(
            choose_xg2_resignation_level(0.0, true, 0.05).unwrap(),
            Some(ResignationLevel::Gammon)
        );
        assert_eq!(
            choose_xg2_resignation_level(0.0, true, 0.049).unwrap(),
            Some(ResignationLevel::Single)
        );
        assert_eq!(
            choose_xg2_resignation_level(0.0, false, 0.9).unwrap(),
            Some(ResignationLevel::Single)
        );
    }

    #[test]
    fn invalid_probabilities_are_rejected() {
        assert!(should_accept_xg2_resignation(ResignationLevel::Single, false, f64::NAN).is_err());
        assert!(choose_xg2_resignation_level(1.1, false, 0.0).is_err());
    }
}
