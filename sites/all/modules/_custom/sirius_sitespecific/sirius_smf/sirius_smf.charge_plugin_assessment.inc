<?php

/**
 * Shared calculation for the SMF Interest and SMF LD charge plugins.
 *
 * A run as of the 1st of month M assesses work month W = M-2.
 *   T = 00:00 on the 1st of M     (the run instant)
 *   S = 00:00 on the 1st of W
 *   E = 00:00 on the 1st of W+1
 * Every window is half-open: an entry dated at or after T does not exist for the run.
 *
 * | Entry                      | ts < S            | S <= ts < E          | E <= ts < T                 |
 * | Charge                     | balance_beginning | charges_in_month     | ignored                     |
 * | Adjustment                 | balance_beginning | adjustments_in_month | payments_since (if credit)  |
 * | Payment                    | balance_beginning | payments_in_month    | payments_since_end_of_month |
 * | Interest / penalty posting | balance_beginning | balance_beginning    | ignored                     |
 *
 * Every posting carries a payment type ("Interest" or "Liquidated Damages", terms in the
 * sirius_payment_type vocabulary). That type, and nothing else, is how a later run recognises an
 * interest or penalty posting.
 *
 * These plugins never run from cron or from the worker-based monthly trigger. They run only when
 * an SMF page sets $context['smf_assessment'], for one employer and one account at a time.
 */

sirius_require('sirius_ledger', 'sirius_ledger.charge_plugin.root.inc');

class Sirius_Smf_Charge_Plugin_Assessment extends Sirius_Ledger_Charge_Plugin {
	// Set by the child classes.
	public $ledger_key_prefix = '';
	public $memo_label = '';
	public $rate_kind = '';

	public function trigger_enabled($trigger_key) { return ($trigger_key == 'manual'); }

	public function employer_settings_enabled() { return FALSE; }

	public function entity_settings_form($form, &$form_state, $entity_node, $plugin_uuid) {
		$form = parent::entity_settings_form($form, $form_state, $entity_node, $plugin_uuid);

		$benefit_options = sirius_trust_benefit_options(FALSE);
		$form['settings']['benefit'] = array(
			'#type' => 'select',
			'#title' => 'Benefit Placeholder',
			'#options' => array(NULL => t('-- Select --')) + $benefit_options,
		);

		sirius_jsonfield_util_set_defaults($form['settings'], $this->entity_settings($entity_node, $plugin_uuid));

		return $form;
	}

	/**
	 * Month boundaries use the site timezone, which is what the ledger and payment pages use
	 * when they turn an entered date into a timestamp.
	 */

	public static function tz() {
		return new DateTimeZone(variable_get('date_default_timezone', date_default_timezone_get()));
	}

	/**
	 * Turn a "Y-m-d" date into the timestamp of midnight on that date, site time.
	 */

	public static function date_to_ts($date) {
		if (!preg_match('/^\d{4}-\d{2}-\d{2}/', (string) $date)) { return NULL; }
		$dt = DateTime::createFromFormat('!Y-m-d', substr($date, 0, 10), self::tz());
		if (!$dt) { return NULL; }
		return $dt->getTimestamp();
	}

	/**
	 * Live runs are off unless the switch is set on this site. The switch lives in the database,
	 * so deploying the code to a site never turns it on.
	 */

	public static function live_enabled() {
		return (sirius_domain_variable_get('sirius_smf_assessment_live', 'No') == 'Yes');
	}

	/**
	 * The earliest as-of date that may be run live.
	 */

	public static function first_asof_date() {
		return sirius_domain_variable_get('sirius_smf_assessment_first_asof', '2027-01-01');
	}

	/**
	 * The rates in force before any rate was entered on this site. Signed off with the fund 11/2/2026.
	 * Interest is the monthly rate as applied; no annual-to-monthly conversion happens anywhere.
	 */

	public static function rate_starting_rows() {
		return array(
			'interest' => array('effective' => '2019-01-01', 'pct' => '0.682', 'user_name' => 'Starting rate', 'ts' => NULL, 'note' => 'Interest, percent per month. Starting rate.', 'starting' => TRUE),
			'ld' => array('effective' => '2019-01-01', 'pct' => '10', 'user_name' => 'Starting rate', 'ts' => NULL, 'note' => 'Liquidated damages, percent. Starting rate.', 'starting' => TRUE),
		);
	}

	public static function rate_kinds() {
		return array('interest' => 'Interest (percent per month)', 'ld' => 'Liquidated damages (percent)');
	}

	/**
	 * Every rate row for a kind ('interest' or 'ld'), oldest first. One shared history per kind:
	 * the same rates apply to every account and every policy.
	 */

	public static function rate_history($kind) {
		$starting = self::rate_starting_rows();
		if (!isset($starting[$kind])) { return array(); }

		$rows = array($starting[$kind]);
		$stored = sirius_domain_variable_get('sirius_smf_assessment_rates', array());
		if (is_array($stored) && isset($stored[$kind]) && is_array($stored[$kind])) {
			foreach ($stored[$kind] as $row) { $rows[] = $row; }
		}
		usort($rows, function($a, $b) { return strcmp($a['effective'], $b['effective']); });
		return $rows;
	}

	/**
	 * The rate in effect on a date: the latest row whose effective date is on or before it.
	 * Returns NULL if no row covers the date.
	 */

	public static function rate_lookup($kind, $date) {
		$found = NULL;
		foreach (self::rate_history($kind) as $row) {
			if (strcmp($row['effective'], $date) <= 0) { $found = $row; }
		}
		if (!$found || !is_numeric($found['pct']) || $found['pct'] <= 0) { return NULL; }
		$found['rate'] = $found['pct'] / 100;
		return $found;
	}

	/**
	 * The payment type each kind of posting carries. The terms are created, and their ids stored
	 * for this site, by the one-off script sirius_smf_oneoff_assessment_payment_types().
	 */

	public static function payment_type_names() {
		return array('interest' => 'Interest', 'ld' => 'Liquidated Damages');
	}

	/**
	 * The payment types that are set up on this site: kind => array('tid' => ..., 'name' => ...).
	 * A kind whose term is missing is left out.
	 */

	public static function payment_type_list() {
		$cache = &drupal_static('sirius_smf_assessment_payment_type_list');
		if (isset($cache)) { return $cache; }

		$cache = array();
		$stored = sirius_domain_variable_get('sirius_smf_assessment_payment_types', array());
		if (!is_array($stored)) { $stored = array(); }
		foreach (self::payment_type_names() as $kind => $name) {
			if (empty($stored[$kind])) { continue; }
			$term = taxonomy_term_load($stored[$kind]);
			if (!$term || $term->vocabulary_machine_name != 'sirius_payment_type') { continue; }
			$cache[$kind] = array('tid' => (int) $term->tid, 'name' => $term->name);
		}
		return $cache;
	}

	public static function payment_type($kind) {
		$list = self::payment_type_list();
		return (isset($list[$kind]) ? $list[$kind] : NULL);
	}

	/**
	 * Work out T, S and E from the as-of timestamp. The as-of must be midnight on the 1st.
	 */

	public function periods($asof_ts) {
		if (!$asof_ts) { return array('success' => FALSE, 'msg' => 'No as-of date. Enter the 1st of the month to run.'); }

		$tz = self::tz();
		$asof = new DateTime('@' . $asof_ts);
		$asof->setTimezone($tz);
		if ($asof->format('d H:i:s') != '01 00:00:00') {
			return array('success' => FALSE, 'msg' => 'The as-of date must be the 1st of a month (got ' . $asof->format('Y-m-d H:i:s T') . '). Nothing was posted.');
		}

		$work_start = clone $asof;
		$work_start->modify('-2 months');
		$work_end = clone $asof;
		$work_end->modify('-1 month');

		return array(
			'success' => TRUE,
			'asof_ts' => $asof->getTimestamp(),
			'asof_date' => $asof->format('Y-m-d'),
			'work_start_ts' => $work_start->getTimestamp(),
			'work_end_ts' => $work_end->getTimestamp(),
			'work_month' => $work_start->format('Y-m'),
			// Unchanged from the earlier build, so a re-run finds the earlier postings.
			'ledger_key_date' => $work_start->format('Ym') . '15',
		);
	}

	/**
	 * Refuse anything that is not a deliberate SMF run for one employer and one account.
	 */

	public function guard(&$context, $mode) {
		if (empty($context['smf_assessment'])) {
			return array('success' => FALSE, 'msg' => 'SMF interest and LD run only from the SMF assessment pages. Skipping.');
		}
		if (empty($context['employer_node']) || empty($context['employer_node']->nid)) {
			return array('success' => FALSE, 'msg' => 'No employer. Nothing was posted.');
		}
		if (empty($context['account_node']) || empty($context['account_node']->nid)) {
			return array('success' => FALSE, 'msg' => 'No account. Nothing was posted.');
		}
		if ($context['policy_settings']['account'] != $context['account_node']->nid) {
			// Each account has its own interest plugin and its own LD plugin. This one belongs to another account.
			return array('success' => TRUE, 'skipped' => TRUE, 'msg' => 'This plugin is set up for a different account. Skipping.');
		}
		if ($context['policy_settings']['participant_type'] != 'employer') {
			return array('success' => FALSE, 'msg' => 'The plugin participant must be EMPLOYER. Nothing was posted.');
		}

		// Both types must exist, in test mode too: the run needs both to recognise earlier postings.
		foreach (self::payment_type_names() as $kind => $name) {
			if (!self::payment_type($kind)) {
				return array('success' => FALSE, 'msg' => "The \"$name\" payment type is not set up on this site. The payment type setup script must be run first. Nothing was posted.");
			}
		}

		$periods = $this->periods($context['ts']);
		if (!$periods['success']) { return $periods; }

		if ($mode == 'live') {
			if (!self::live_enabled()) {
				return array('success' => FALSE, 'msg' => 'Live runs are switched off on this site. Nothing was posted. Run in test mode instead.');
			}
			$first_asof_date = self::first_asof_date();
			$first_asof_ts = self::date_to_ts($first_asof_date);
			if (!$first_asof_ts) {
				return array('success' => FALSE, 'msg' => 'The earliest live as-of date is not set correctly. Nothing was posted.');
			}
			if ($periods['asof_ts'] < $first_asof_ts) {
				return array('success' => FALSE, 'msg' => "Live runs before $first_asof_date are not allowed. Nothing was posted.");
			}
		}

		return $periods;
	}

	/**
	 * Is this entry an interest or penalty posting? It is if it carries the Interest or Liquidated
	 * Damages payment type: stamped on the entry (every posting these plugins make), or on the
	 * payment record the entry points at (one entered by hand with that type).
	 */

	public function is_assessment($entry, $payment_types) {
		$tids = array();
		foreach (self::payment_type_list() as $payment_type) { $tids[] = $payment_type['tid']; }

		$json = $entry['ledger_json'];
		if (!is_array($json)) { $json = json_decode((string) $json, TRUE); }
		if (is_array($json) && !empty($json['payment_type']['tid']) && in_array((int) $json['payment_type']['tid'], $tids)) {
			return TRUE;
		}

		$reference_nid = $entry['ledger_reference'];
		if ($reference_nid && isset($payment_types[$reference_nid]) && in_array((int) $payment_types[$reference_nid]['tid'], $tids)) {
			return TRUE;
		}

		return FALSE;
	}

	/**
	 * Look up the payment type of each entry that points at a payment record.
	 * Returns reference nid => array('tid' => ..., 'name' => ...). Entries that point at anything else
	 * (a pay period, an employer) are simply absent.
	 */

	public function payment_types($entries) {
		$nids = array();
		foreach ($entries as $entry) {
			if ($entry['ledger_reference']) { $nids[$entry['ledger_reference']] = (int) $entry['ledger_reference']; }
		}

		$result = array();
		foreach (array_chunk(array_values($nids), 1000) as $chunk) {
			$sql = "select entity_id, taxonomy_term_data.tid, name from field_data_field_sirius_payment_type ";
			$sql .= "join taxonomy_term_data on taxonomy_term_data.tid = field_sirius_payment_type_tid ";
			$sql .= "where entity_type = 'node' and deleted = 0 and entity_id in (:nids) ";
			$stmt = sirius_sql_query($sql, array(':nids' => $chunk));
			while ($hr = $stmt->fetchAssoc()) { $result[$hr['entity_id']] = array('tid' => (int) $hr['tid'], 'name' => $hr['name']); }
		}
		return $result;
	}

	/**
	 * Is this entry an adjustment?
	 *
	 * An entry from a payment record is an adjustment only if the record's payment type says so
	 * ("Adjustment - Charge", "Adjustment - Credit"). Words that staff typed into the note do not count.
	 * Any other entry (pay period charges and their corrections) has a system-written memo, and is an
	 * adjustment when that memo says so.
	 */

	public function is_adjustment($entry, $payment_types) {
		$reference_nid = $entry['ledger_reference'];
		if ($reference_nid && isset($payment_types[$reference_nid])) {
			return (bool) preg_match('/^adjustment\b/i', trim($payment_types[$reference_nid]['name']));
		}
		return (bool) preg_match('/adjustment/i', (string) $entry['ledger_memo']);
	}

	/**
	 * Read the ledger and sort every entry before T into its bucket.
	 */

	public function assess(&$context, $mode) {
		$periods = $this->guard($context, $mode);
		if (!empty($periods['skipped'])) {
			sirius_minilog($periods['msg']);
			return $periods;
		}
		if (!$periods['success']) {
			sirius_minilog($periods['msg'], 'error');
			$context['smf_assessment_error'][$this->type] = $periods['msg'];
			return $periods;
		}

		// The rate is the one in effect on the as-of date. A re-run of a past period therefore uses
		// that period's rate, not today's. With no rate, the run fails and posts nothing.
		$rate_row = self::rate_lookup($this->rate_kind, $periods['asof_date']);
		if (!$rate_row) {
			$msg = "No " . $this->name . " rate covers the as-of date $periods[asof_date]. Nothing was posted.";
			sirius_minilog($msg, 'error');
			$context['smf_assessment_error'][$this->type] = $msg;
			return array('success' => FALSE, 'msg' => $msg);
		}
		$periods['rate'] = $rate_row['rate'];
		$periods['rate_pct'] = $rate_row['pct'];
		$periods['rate_effective'] = $rate_row['effective'];

		$employer_nid = $context['employer_node']->nid;
		$account_nid = $context['account_node']->nid;
		sirius_minilog("Running as of $periods[asof_date], assessing work month $periods[work_month]");
		sirius_minilog("Rate: $rate_row[pct]% effective $rate_row[effective]");

		// Everything before S, of every type.
		$params = array();
		$params['ledger_participant'] = $employer_nid;
		$params['ledger_account'] = $account_nid;
		$params['ledger_ts_max'] = $periods['work_start_ts'] - 1;
		$params['balance'] = TRUE;
		$balance_beginning_of_month = (float) sirius_ledger_ar_fetch($params);

		// Everything from S up to, but not including, T.
		$params = array();
		$params['ledger_participant'] = $employer_nid;
		$params['ledger_account'] = $account_nid;
		$params['ledger_ts_min'] = $periods['work_start_ts'];
		$params['ledger_ts_max'] = $periods['asof_ts'] - 1;
		$params['unsorted'] = TRUE;
		$entries = sirius_ledger_ar_fetch($params);
		$payment_types = $this->payment_types($entries);

		$noninterest_charges_in_month = $adjustments_in_month = $noninterest_payments_in_month = $payments_since_end_of_month = 0;

		// What the run deliberately leaves out, so the page can say so.
		$not_counted = array('later_charges_count' => 0, 'later_charges_amt' => 0, 'later_assessments_count' => 0, 'on_or_after_run_count' => 0);
		foreach ($entries as $entry) {
			$amt = (float) $entry['ledger_amount'];
			$in_month = ($entry['ledger_ts'] < $periods['work_end_ts']);

			if ($this->is_assessment($entry, $payment_types)) {
				// Earlier interest and penalty postings stay in the full balance. In the gap they are ignored.
				if ($in_month) { $balance_beginning_of_month += $amt; } else { ++$not_counted['later_assessments_count']; }
				continue;
			}

			if ($in_month) {
				if ($this->is_adjustment($entry, $payment_types)) {
					$adjustments_in_month += $amt;
				} else if ($amt > 0) {
					$noninterest_charges_in_month += $amt;
				} else if ($amt < 0) {
					$noninterest_payments_in_month += $amt;
				}
			} else {
				// Between the end of the work month and the run: payments and credits count, new charges do not.
				if ($amt < 0) {
					$payments_since_end_of_month += $amt;
				} else if ($amt > 0) {
					++$not_counted['later_charges_count'];
					$not_counted['later_charges_amt'] += $amt;
				}
			}
		}
		$not_counted['later_charges_amt'] = round($not_counted['later_charges_amt'], 2);

		// Entries dated at or after the run instant do not exist for this run.
		$sql = "select count(*) as c from sirius_ledger_ar where ledger_participant = :participant and ledger_account = :account and ledger_ts >= :ts";
		$stmt = sirius_sql_query($sql, array(':participant' => $employer_nid, ':account' => $account_nid, ':ts' => $periods['asof_ts']));
		$hr = $stmt->fetchAssoc();
		$not_counted['on_or_after_run_count'] = (int) $hr['c'];

		$balance_beginning_of_month = round($balance_beginning_of_month, 2);
		$noninterest_charges_in_month = round($noninterest_charges_in_month, 2);
		$adjustments_in_month = round($adjustments_in_month, 2);
		$noninterest_payments_in_month = round($noninterest_payments_in_month, 2);
		$payments_since_end_of_month = round($payments_since_end_of_month, 2);

		$total = round($balance_beginning_of_month + $noninterest_charges_in_month + $adjustments_in_month + $noninterest_payments_in_month + $payments_since_end_of_month, 2);
		$month_net = round($noninterest_charges_in_month + $adjustments_in_month, 2);

		sirius_minilog("balance_beginning_of_month: $balance_beginning_of_month");
		sirius_minilog("noninterest_charges_in_month: $noninterest_charges_in_month");
		sirius_minilog("adjustments_in_month: $adjustments_in_month");
		sirius_minilog("noninterest_payments_in_month: $noninterest_payments_in_month");
		sirius_minilog("payments_since_end_of_month: $payments_since_end_of_month");
		sirius_minilog("total = balance_beginning_of_month + noninterest_charges_in_month + adjustments_in_month + noninterest_payments_in_month + payments_since_end_of_month");
		sirius_minilog("      = $total");
		sirius_minilog("month_net = noninterest_charges_in_month + adjustments_in_month");
		sirius_minilog("      = $month_net");

		$periods['buckets'] = array(
			'balance_beginning_of_month' => $balance_beginning_of_month,
			'noninterest_charges_in_month' => $noninterest_charges_in_month,
			'adjustments_in_month' => $adjustments_in_month,
			'noninterest_payments_in_month' => $noninterest_payments_in_month,
			'payments_since_end_of_month' => $payments_since_end_of_month,
			'total' => $total,
			'month_net' => $month_net,
		);
		$periods['not_counted'] = $not_counted;
		return $periods;
	}

	/**
	 * Round a positive amount half-up to cents. The small nudge stops a value such as 3.445
	 * (held in binary as 3.44499...) from rounding down.
	 */

	public function round_cents($amt) {
		return round($amt + 0.000000001, 2);
	}

	/**
	 * Hand the amount to the ledger. The parent posts only the difference from what was
	 * already posted for this employer, account and work month.
	 */

	public function post(&$context, $mode, $periods, $amt, $calc) {
		// $calc is a short plain-language statement of how the amount was worked out, for the memo.
		$amt_formatted = number_format($amt, 2);
		$ledger_key = $this->ledger_key_prefix . '|' . $context['employer_node']->nid . '|' . $context['account_node']->nid . '|' . $periods['ledger_key_date'];
		$memo = $this->memo_label . ": $amt_formatted = $calc (work month $periods[work_month], run as of $periods[asof_date])";
		$memo = substr($memo, 0, 255);

		// If this period was already posted and the amount has changed, the parent posts the difference.
		// Say in the memo what was corrected, which period, and why.
		$probe = array();
		$probe['ledger_participant'] = $context['employer_node']->nid;
		$probe['ledger_account'] = $context['account_node']->nid;
		$probe['ledger_key'] = $ledger_key;
		$previous_entries = sirius_ledger_ar_fetch($probe);
		if ($previous_entries) {
			$previous_total = 0;
			foreach ($previous_entries as $previous_entry) { $previous_total += $previous_entry['ledger_amount']; }
			$previous_total = round($previous_total, 2);
			if ($previous_total != round($amt, 2)) {
				$reason = trim((string) (isset($context['smf_assessment_reason']) ? $context['smf_assessment_reason'] : ''));
				if ($reason === '') { $reason = 'not given'; }
				// The parent adds "ADJUSTMENT: " in front, and the memo column holds 255 characters. The reason
				// comes before the calculation so that a long reason is never the part that gets cut off.
				$memo = $this->memo_label . ": correction of " . number_format($amt - $previous_total, 2);
				$memo .= " for work month $periods[work_month], run as of $periods[asof_date].";
				$memo .= " Was " . number_format($previous_total, 2) . ", now $amt_formatted.";
				$memo .= " Reason: $reason.";
				$memo .= " Now = $calc";
				$memo = substr($memo, 0, 243);
			}
		}

		$entry = array();
		$entry['ledger_participant'] = $context['employer_node']->nid;
		$entry['ledger_reference'] = $context['policy_node']->nid;
		$entry['ledger_key'] = $ledger_key;
		$entry['ledger_memo'] = $memo;
		$entry['ledger_amount'] = $amt;
		// The payment type of this posting. A correction carries the same type as the posting it corrects.
		$entry['ledger_json']['payment_type'] = self::payment_type($this->rate_kind);
		$entry['ledger_json']['smf_assessment'] = array(
			'work_month' => $periods['work_month'],
			'asof_date' => $periods['asof_date'],
			'rate' => $periods['rate'],
			'rate_pct' => $periods['rate_pct'],
			'rate_effective' => $periods['rate_effective'],
			'calc' => $calc,
			'buckets' => $periods['buckets'],
		);
		$context['entry'] = $entry;

		// A correction is dated at the original run date, not today, so that re-running the periods
		// that follow sees it. The time it was actually entered is kept in the entry's tracking data.
		$context['adjustment_keep_ts'] = TRUE;
		$result = parent::charge($context, $mode);
		unset($context['adjustment_keep_ts']);

		// Tell the page that started the run what happened: the correct amount for the period,
		// and the difference this run posts (or, in test mode, would post).
		if (is_array($result) && !empty($result['success']) && isset($result['entry'])) {
			$change = round((float) $result['amt'], 2);
			$context['smf_assessment_result'][$this->type] = array(
				'amt' => $amt,
				'change' => $change,
				'already_posted' => round($amt - $change, 2),
				'calc' => $calc,
				'rate_pct' => $periods['rate_pct'],
				'rate_effective' => $periods['rate_effective'],
				'asof_ts' => $periods['asof_ts'],
				'work_start_ts' => $periods['work_start_ts'],
				'work_end_ts' => $periods['work_end_ts'],
				'buckets' => $periods['buckets'],
				'not_counted' => $periods['not_counted'],
			);
		} else {
			$context['smf_assessment_error'][$this->type] = $this->name . ' could not be written to the ledger. See the log.';
		}
		return $result;
	}
}
