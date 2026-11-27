<?php

/**
 * Running SMF interest and LD. Used by the one-employer tab and by the all-employers page.
 *
 * A run is always started by a person, always for one account and one as-of date, and
 * always as of the 1st of a month. Nothing here is called from cron.
 */

sirius_require('sirius_smf', 'sirius_smf.charge_plugin_assessment.inc');

/**
 * Run interest and LD for one employer and one account.
 *
 * Returns one result row:
 *   employer_nid, employer_title,
 *   interest, ld                   the correct amounts for the period
 *   interest_change, ld_change     what this run posts (live) or would post (test)
 *   errors                         array of messages; empty when both ran
 */

function sirius_smf_assessment_run_employer($employer_nid, $account_nid, $asof_ts, $mode, $reason = '') {
	if ($mode != 'live') { $mode = 'test'; }

	$employer_node = node_load($employer_nid);
	$account_node = node_load($account_nid);

	$row = array(
		'employer_nid' => $employer_nid,
		'employer_title' => ($employer_node ? $employer_node->title : "[missing employer $employer_nid]"),
		'interest' => NULL,
		'ld' => NULL,
		'interest_change' => NULL,
		'ld_change' => NULL,
		'errors' => array(),
	);

	if (!$employer_node || $employer_node->type != 'grievance_shop') {
		$row['errors'][] = 'Not an employer.';
		return $row;
	}
	if (!$account_node || $account_node->type != 'sirius_ledger_account') {
		$row['errors'][] = 'Not an account.';
		return $row;
	}

	$context = array();
	$context['employer_node'] = $employer_node;
	$context['account_node'] = $account_node;
	$context['ts'] = $asof_ts;
	$context['trigger'] = 'manual';
	$context['smf_assessment'] = TRUE;
	$context['mode'] = $mode;
	$context['smf_assessment_reason'] = $reason;

	sirius_minilog("Generating interest and LD for " . $employer_node->title . " / " . $account_node->title . " (mode = $mode)");
	sirius_minilog_indent();
	sirius_ledger_charge_plugin_charge_all($context, $mode);
	sirius_minilog_outdent();

	foreach (array('smf_interest' => 'interest', 'smf_ld' => 'ld') as $type => $key) {
		if (!empty($context['smf_assessment_error'][$type])) {
			$row['errors'][] = $context['smf_assessment_error'][$type];
		} else if (empty($context['smf_assessment_result'][$type])) {
			$name = ($type == 'smf_ld' ? 'SMF LD' : 'SMF Interest');
			$msg = "$name did not run. Check that the policy has a $name plugin set to this account.";
			sirius_minilog($msg, 'error');
			$row['errors'][] = $msg;
		} else {
			$row[$key] = $context['smf_assessment_result'][$type]['amt'];
			$row[$key . '_change'] = $context['smf_assessment_result'][$type]['change'];
			$row['detail'][$key] = $context['smf_assessment_result'][$type];
		}
	}
	$row['errors'] = array_values(array_unique($row['errors']));

	return $row;
}

/**
 * Record a live run: who, when, scope, as-of date and what was posted.
 * Test runs write nothing at all, so they are not recorded.
 */

function sirius_smf_assessment_log_run($mode, $scope, $account_nid, $asof_ts, $rows, $excluded_nids = array(), $reason = '') {
	if ($mode != 'live') { return NULL; }

	global $user;
	$asof_date = sirius_smf_assessment_date($asof_ts);

	$interest_change = $ld_change = $error_count = 0;
	foreach ($rows as $row) {
		$interest_change += (float) $row['interest_change'];
		$ld_change += (float) $row['ld_change'];
		if ($row['errors']) { ++$error_count; }
	}

	$json = array();
	$json['smf_assessment_run'] = array(
		'uid' => $user->uid,
		'user_name' => $user->name,
		'ts' => time(),
		'mode' => $mode,
		'scope' => $scope,
		'account_nid' => $account_nid,
		'account_name' => sirius_node_title($account_nid),
		'asof_date' => $asof_date,
		'reason' => $reason,
		'rates' => array(
			'interest' => Sirius_Smf_Charge_Plugin_Assessment::rate_lookup('interest', $asof_date),
			'ld' => Sirius_Smf_Charge_Plugin_Assessment::rate_lookup('ld', $asof_date),
		),
		'employer_count' => count($rows),
		'excluded_nids' => array_values($excluded_nids),
		'interest_posted' => round($interest_change, 2),
		'ld_posted' => round($ld_change, 2),
		'error_count' => $error_count,
		'rows' => array_values($rows),
	);

	$scope_label = ($scope == 'all' ? 'all employers' : 'one employer');
	$message = "Interest and LD run as of $asof_date, $scope_label, " . count($rows) . " run, " . count($excluded_nids) . " left out";
	$summary = "Posted interest " . number_format($interest_change, 2) . ", LD " . number_format($ld_change, 2) . ". Errors: $error_count.";

	$handler_nids = array($account_nid);
	if ($scope != 'all' && count($rows) == 1) {
		$row = reset($rows);
		$handler_nids[] = $row['employer_nid'];
	}

	return sirius_log('smf:assessment', 'run', $message, $summary, "$account_nid/$asof_date/$scope", $handler_nids, NULL, $json);
}

/**
 * The employers that have any entry in the account. Returns nid => title.
 */

function sirius_smf_assessment_employers($account_nid) {
	$sql = "select distinct node.nid, node.title from sirius_ledger_ar ";
	$sql .= "join node on node.nid = sirius_ledger_ar.ledger_participant and node.type = 'grievance_shop' ";
	$sql .= "where ledger_account = :account_nid ";
	$sql .= "order by node.title, node.nid ";
	$stmt = sirius_sql_query($sql, array(':account_nid' => $account_nid));
	$employers = array();
	while ($hr = $stmt->fetchAssoc()) { $employers[$hr['nid']] = $hr['title']; }
	return $employers;
}

function sirius_smf_assessment_date($ts) {
	$dt = new DateTime('@' . $ts);
	$dt->setTimezone(Sirius_Smf_Charge_Plugin_Assessment::tz());
	return $dt->format('Y-m-d');
}

/**
 * Shared form checks: the as-of date must be the 1st, and live needs the switch.
 * Returns the as-of timestamp, or NULL after setting a form error.
 */

function sirius_smf_assessment_form_validate_asof($date_value, $mode, $date_element = 'date', $mode_element = 'mode') {
	$date = substr((string) $date_value, 0, 10);
	$ts = Sirius_Smf_Charge_Plugin_Assessment::date_to_ts($date);
	if (!$ts) {
		form_set_error($date_element, t('Enter an as-of date.'));
		return NULL;
	}
	if (substr($date, 8, 2) != '01') {
		form_set_error($date_element, t('The as-of date must be the 1st of a month.'));
		return NULL;
	}

	if ($mode == 'live') {
		if (!Sirius_Smf_Charge_Plugin_Assessment::live_enabled()) {
			form_set_error($mode_element, t('Live runs are switched off on this site. Use test mode.'));
			return NULL;
		}
		$first_asof_date = Sirius_Smf_Charge_Plugin_Assessment::first_asof_date();
		if ($ts < Sirius_Smf_Charge_Plugin_Assessment::date_to_ts($first_asof_date)) {
			form_set_error($date_element, t('Live runs before @date are not allowed.', array('@date' => $first_asof_date)));
			return NULL;
		}
	}

	return $ts;
}

function sirius_smf_assessment_status_html() {
	if (Sirius_Smf_Charge_Plugin_Assessment::live_enabled()) {
		$status = t('Live runs are switched ON on this site, for as-of dates from @date.', array('@date' => Sirius_Smf_Charge_Plugin_Assessment::first_asof_date()));
	} else {
		$status = t('Live runs are switched OFF on this site. Only test mode will run.');
	}
	$html = '<p><strong>' . $status . '</strong></p>';

	$payment_types = Sirius_Smf_Charge_Plugin_Assessment::payment_type_list();
	$missing = array();
	foreach (Sirius_Smf_Charge_Plugin_Assessment::payment_type_names() as $kind => $name) {
		if (!isset($payment_types[$kind])) { $missing[] = $name; }
	}
	if ($missing) {
		$html .= '<p><strong>' . t('Payment types not set up on this site: @names. Nothing will run, in test or live mode, until the payment type setup script has been run.', array('@names' => join(', ', $missing))) . '</strong></p>';
	}
	return $html;
}

/**
 * Format an amount as dollars: $1,234.56, or -$1,234.56 for a credit. NULL shows as blank.
 */

function sirius_smf_assessment_money($amt) {
	if ($amt === NULL) { return ''; }
	$amt = round((float) $amt, 2);
	return ($amt < 0 ? '-' : '') . '$' . number_format(abs($amt), 2);
}

/**
 * Render result rows as a table with totals.
 */

function sirius_smf_assessment_render_rows($rows, $mode) {
	$change_label = ($mode == 'live' ? t('posted') : t('would post'));
	$header = array(
		t('Employer'),
		t('Interest'),
		t('LD'),
		t('Interest @label', array('@label' => $change_label)),
		t('LD @label', array('@label' => $change_label)),
		t('Problems'),
	);

	$fmt = 'sirius_smf_assessment_money';

	$table_rows = array();
	$totals = array('interest' => 0, 'ld' => 0, 'interest_change' => 0, 'ld_change' => 0);
	foreach ($rows as $row) {
		foreach ($totals as $key => $ignore) { $totals[$key] += (float) $row[$key]; }
		$table_rows[] = array(
			check_plain($row['employer_title']),
			$fmt($row['interest']),
			$fmt($row['ld']),
			$fmt($row['interest_change']),
			$fmt($row['ld_change']),
			check_plain(join(' ', $row['errors'])),
		);
	}
	$table_rows[] = array(
		'<strong>' . t('Total (@count employers)', array('@count' => count($rows))) . '</strong>',
		'<strong>' . $fmt($totals['interest']) . '</strong>',
		'<strong>' . $fmt($totals['ld']) . '</strong>',
		'<strong>' . $fmt($totals['interest_change']) . '</strong>',
		'<strong>' . $fmt($totals['ld_change']) . '</strong>',
		'',
	);

	return theme('table', array('header' => $header, 'rows' => $table_rows));
}

///////////////////////////////////////
// Rate history
///////////////////////////////////////

/**
 * The latest as-of date that has a live posting for a kind, or NULL if nothing has been posted.
 * Rate rows on or before this date are locked, and a new row must take effect after it, so that
 * a re-run of a period already assessed always finds the rate it was assessed with.
 */

function sirius_smf_assessment_rate_latest_posted_asof($kind) {
	$prefixes = array('interest' => 'INTEREST|', 'ld' => 'LD|');
	if (!isset($prefixes[$kind])) { return NULL; }

	$sql = "select ledger_json from sirius_ledger_ar where ledger_key like :prefix";
	$stmt = sirius_sql_query($sql, array(':prefix' => db_like($prefixes[$kind]) . '%'));
	$latest = NULL;
	while ($hr = $stmt->fetchAssoc()) {
		$json = json_decode((string) $hr['ledger_json'], TRUE);
		if (!is_array($json) || empty($json['smf_assessment']['asof_date'])) { continue; }
		$asof_date = $json['smf_assessment']['asof_date'];
		if ($latest === NULL || strcmp($asof_date, $latest) > 0) { $latest = $asof_date; }
	}
	return $latest;
}

/**
 * Add a rate row. Rows are only ever added; nothing is rewritten.
 */

function sirius_smf_assessment_rate_add($kind, $effective, $pct, $note) {
	$kinds = Sirius_Smf_Charge_Plugin_Assessment::rate_kinds();
	if (!isset($kinds[$kind])) { return array('success' => FALSE, 'msg' => 'Choose interest or liquidated damages.'); }
	if (!preg_match('/^\d{4}-\d{2}-01$/', $effective) || !Sirius_Smf_Charge_Plugin_Assessment::date_to_ts($effective)) {
		return array('success' => FALSE, 'msg' => 'The effective date must be the 1st of a month, as YYYY-MM-01.');
	}
	if (!is_numeric($pct) || $pct <= 0 || $pct >= 100) {
		return array('success' => FALSE, 'msg' => 'Enter the rate as a percent greater than 0 and less than 100, for example 0.682 or 10.');
	}
	if (trim($note) === '') { return array('success' => FALSE, 'msg' => 'Enter a note saying why the rate is changing.'); }

	foreach (Sirius_Smf_Charge_Plugin_Assessment::rate_history($kind) as $row) {
		if ($row['effective'] == $effective) { return array('success' => FALSE, 'msg' => "There is already a rate effective $effective."); }
	}

	$latest = sirius_smf_assessment_rate_latest_posted_asof($kind);
	if ($latest !== NULL && strcmp($effective, $latest) <= 0) {
		return array('success' => FALSE, 'msg' => "Runs have already been posted as of $latest. A new rate must take effect after that date.");
	}

	global $user;
	$row = array(
		'effective' => $effective,
		'pct' => (string) $pct,
		'uid' => $user->uid,
		'user_name' => $user->name,
		'ts' => time(),
		'note' => trim($note),
	);

	$stored = sirius_domain_variable_get('sirius_smf_assessment_rates', array());
	if (!is_array($stored)) { $stored = array(); }
	$stored[$kind][] = $row;
	sirius_domain_variable_set('sirius_smf_assessment_rates', $stored);

	sirius_log('smf:assessment', 'rate_add', "Rate added: $kind $pct% effective $effective", trim($note), '', array(), NULL, array('smf_assessment_rate' => array('kind' => $kind) + $row));
	return array('success' => TRUE, 'msg' => "Added: $kinds[$kind] $pct% effective $effective.");
}

/**
 * Remove a rate row that was entered by mistake. Only a row that no posted run can have used.
 */

function sirius_smf_assessment_rate_remove($kind, $effective) {
	$stored = sirius_domain_variable_get('sirius_smf_assessment_rates', array());
	if (!is_array($stored) || empty($stored[$kind])) { return array('success' => FALSE, 'msg' => 'Rate not found.'); }

	$latest = sirius_smf_assessment_rate_latest_posted_asof($kind);
	if ($latest !== NULL && strcmp($effective, $latest) <= 0) {
		return array('success' => FALSE, 'msg' => "Runs have been posted as of $latest, so the rate effective $effective can no longer be removed.");
	}

	$found = NULL;
	foreach ($stored[$kind] as $delta => $row) {
		if ($row['effective'] == $effective) { $found = $row; unset($stored[$kind][$delta]); }
	}
	if (!$found) { return array('success' => FALSE, 'msg' => 'Rate not found.'); }
	$stored[$kind] = array_values($stored[$kind]);
	sirius_domain_variable_set('sirius_smf_assessment_rates', $stored);

	global $user;
	sirius_log('smf:assessment', 'rate_remove', "Rate removed: $kind $found[pct]% effective $effective", '', '', array(), NULL, array('smf_assessment_rate_removed' => array('kind' => $kind, 'removed_by' => $user->name, 'ts' => time(), 'row' => $found)));
	return array('success' => TRUE, 'msg' => "Removed the rate effective $effective.");
}

///////////////////////////////////////
// The worked calculation for one employer
///////////////////////////////////////

/**
 * Show, step by step, how interest and LD were worked out for one employer.
 * $row is a result row from sirius_smf_assessment_run_employer(), with its 'detail'.
 */

function sirius_smf_assessment_render_breakdown($row, $mode, $reason = '') {
	if (empty($row['detail'])) { return ''; }
	$interest = (isset($row['detail']['interest']) ? $row['detail']['interest'] : NULL);
	$ld = (isset($row['detail']['ld']) ? $row['detail']['ld'] : NULL);
	$any = ($interest ? $interest : $ld);
	if (!$any) { return ''; }

	$tz = Sirius_Smf_Charge_Plugin_Assessment::tz();
	$day = function($ts, $format = 'M j, Y') use ($tz) {
		$dt = new DateTime('@' . $ts);
		$dt->setTimezone($tz);
		return $dt->format($format);
	};
	$money = 'sirius_smf_assessment_money';

	$asof = $day($any['asof_ts']);
	$work_start = $day($any['work_start_ts']);
	$work_month = $day($any['work_start_ts'], 'F Y');
	$work_month_short = $day($any['work_start_ts'], 'F');
	$gap_start = $day($any['work_end_ts']);
	$gap_end = $day($any['asof_ts'] - 1);
	$buckets = $any['buckets'];
	$not_counted = $any['not_counted'];
	$live = ($mode == 'live');

	$num = array('style' => 'text-align: right; white-space: nowrap; padding-right: 24px;');
	$line = function($label, $amt, $strong = FALSE) use ($money, $num) {
		$label = check_plain($label);
		$value = $money($amt);
		if ($strong) { $label = "<strong>$label</strong>"; $value = "<strong>$value</strong>"; }
		return array($label, array('data' => $value) + $num);
	};

	$html = '<div class="sirius-smf-assessment-breakdown" style="max-width: 760px;">';
	$html .= '<p>' . t('Run as of @asof. Assesses @month, which was due by @due.', array('@asof' => $asof, '@month' => $work_month, '@due' => $gap_end)) . ' ';
	$html .= '<strong>' . ($live ? t('Live run.') : t('Test run, nothing posted.')) . '</strong></p>';

	//
	// 1. What was owed
	//

	$html .= '<h4>' . t('1. What was owed at 12:00am on @asof', array('@asof' => $asof)) . '</h4>';
	$rows = array();
	$rows[] = $line(t('Balance before @date, including earlier interest and LD', array('@date' => $work_start)), $buckets['balance_beginning_of_month']);
	$rows[] = $line(t('Charges in @month', array('@month' => $work_month_short)), $buckets['noninterest_charges_in_month']);
	$rows[] = $line(t('Adjustments in @month', array('@month' => $work_month_short)), $buckets['adjustments_in_month']);
	$rows[] = $line(t('Payments in @month', array('@month' => $work_month_short)), $buckets['noninterest_payments_in_month']);
	$rows[] = $line(t('Payments and credits @start to @end', array('@start' => $gap_start, '@end' => $gap_end)), $buckets['payments_since_end_of_month']);
	$rows[] = $line(t('Total outstanding'), $buckets['total'], TRUE);
	$html .= theme('table', array('rows' => $rows));

	$notes = array();
	if ($not_counted['later_charges_count']) {
		$notes[] = format_plural($not_counted['later_charges_count'], '1 charge dated @start to @end (@amt). It belongs to a later month.', '@count charges dated @start to @end (@amt). They belong to a later month.', array('@start' => $gap_start, '@end' => $gap_end, '@amt' => $money($not_counted['later_charges_amt'])));
	}
	if ($not_counted['later_assessments_count']) {
		$notes[] = format_plural($not_counted['later_assessments_count'], '1 interest or LD posting dated @start to @end. It is first counted two months after it is posted, like any other bill.', '@count interest or LD postings dated @start to @end. They are first counted two months after they are posted, like any other bill.', array('@start' => $gap_start, '@end' => $gap_end));
	}
	if ($not_counted['on_or_after_run_count']) {
		$notes[] = format_plural($not_counted['on_or_after_run_count'], '1 entry dated @asof or later. A payment dated on the run date is late.', '@count entries dated @asof or later. A payment dated on the run date is late.', array('@asof' => $asof));
	}
	if ($notes) {
		$html .= '<p><em>' . t('Not counted in this run:') . '</em></p><ul><li>' . join('</li><li>', $notes) . '</li></ul>';
	}

	//
	// 2. Interest
	//

	$html .= '<h4>' . t('2. Interest') . '</h4>';
	if (!$interest) {
		$html .= '<p>' . t('Interest was not calculated. See the problems listed above.') . '</p>';
	} else {
		$rows = array();
		if ($buckets['total'] > 0) {
			$rows[] = $line(t('@total total outstanding x @pct% per month', array('@total' => $money($buckets['total']), '@pct' => $interest['rate_pct'])), $interest['amt'], TRUE);
		} else {
			$rows[] = $line(t('Nothing was outstanding, so no interest is charged'), 0, TRUE);
		}
		$html .= theme('table', array('rows' => $rows));
		$html .= '<p><em>' . t('Interest is charged on everything outstanding, including unpaid interest and LD. Rate effective @date.', array('@date' => $interest['rate_effective'])) . '</em></p>';
	}

	//
	// 3. Liquidated damages
	//

	$html .= '<h4>' . t('3. Liquidated damages') . '</h4>';
	if (!$ld) {
		$html .= '<p>' . t('Liquidated damages were not calculated. See the problems listed above.') . '</p>';
	} else {
		$base = min($buckets['month_net'], $buckets['total']);
		$rows = array();
		$rows[] = $line(t('@month charges and adjustments', array('@month' => $work_month_short)), $buckets['month_net']);
		$rows[] = $line(t('Total outstanding'), $buckets['total']);
		if ($base > 0) {
			$rows[] = $line(t('The smaller of the two: the part of @month still unpaid', array('@month' => $work_month_short)), $base);
			$rows[] = $line(t('@base x @pct%', array('@base' => $money($base), '@pct' => $ld['rate_pct'])), $ld['amt'], TRUE);
		} else {
			$rows[] = $line(t('Nothing from @month is unpaid, so no liquidated damages are charged', array('@month' => $work_month_short)), 0, TRUE);
		}
		$html .= theme('table', array('rows' => $rows));
		$html .= '<p><em>' . t('Payments pay off the oldest balance first, so @month counts as unpaid while anything older is still owed. Rate effective @date.', array('@month' => $work_month_short, '@date' => $ld['rate_effective'])) . '</em></p>';
	}

	//
	// 4. What this run posts
	//

	$html .= '<h4>' . ($live ? t('4. What this run posted') : t('4. What this run would post')) . '</h4>';
	$header = array('', array('data' => t('Correct amount')) + $num, array('data' => t('Already posted')) + $num, array('data' => ($live ? t('Posted now') : t('Would post'))) + $num);
	$rows = array();
	foreach (array(t('Interest') => $interest, t('Liquidated damages') => $ld) as $label => $detail) {
		if (!$detail) { continue; }
		$rows[] = array(
			$label,
			array('data' => $money($detail['amt'])) + $num,
			array('data' => $money($detail['already_posted'])) + $num,
			array('data' => '<strong>' . $money($detail['change']) . '</strong>') + $num,
		);
	}
	$html .= theme('table', array('header' => $header, 'rows' => $rows));
	if (trim($reason) !== '') {
		$html .= '<p><em>' . t('Reason for re-run: @reason', array('@reason' => $reason)) . '</em></p>';
	}

	$html .= '</div>';
	return $html;
}

///////////////////////////////////////
// Purge (stage only)
///////////////////////////////////////

/**
 * On production the ledger is append-only: interest and LD entries are never deleted.
 * Purging exists so that testing on stage can start clean, and is allowed only on a site
 * whose folder name contains "stage".
 */

function sirius_smf_assessment_purge_allowed() {
	return (stripos(DRUPAL_ROOT, 'stage') !== FALSE);
}

/**
 * The purge is deliberately wider than the calculation: it removes anything stamped with the
 * Interest or Liquidated Damages payment type, and also anything an earlier build posted before
 * the types existed (found by plugin or by ledger key).
 */

function sirius_smf_assessment_purge_where() {
	$where = "where (ledger_key like 'INTEREST|%' or ledger_key like 'LD|%' ";
	$where .= "or ledger_json like '%\"type_id\":\"smf_interest\"%' or ledger_json like '%\"type_id\":\"smf_ld\"%' ";
	foreach (Sirius_Smf_Charge_Plugin_Assessment::payment_type_list() as $payment_type) {
		$where .= "or ledger_json like '%\"payment_type\":{\"tid\":" . ((int) $payment_type['tid']) . ",%' ";
	}
	$where .= ") ";
	return $where;
}

/**
 * What a purge would delete, per account.
 */

function sirius_smf_assessment_purge_summary() {
	$sql = "select ledger_account, count(*) as c, count(distinct ledger_participant) as p, sum(ledger_amount) as s ";
	$sql .= "from sirius_ledger_ar " . sirius_smf_assessment_purge_where() . "group by ledger_account";
	$stmt = sirius_sql_query($sql, array());
	$rows = array();
	while ($hr = $stmt->fetchAssoc()) { $rows[] = $hr; }
	return $rows;
}

function sirius_smf_assessment_purge() {
	if (!sirius_smf_assessment_purge_allowed()) {
		return array('success' => FALSE, 'msg' => 'Purging is only allowed on the stage site. Nothing was deleted.');
	}

	$where = sirius_smf_assessment_purge_where();

	// Remember whose balances need recalculating, then delete, then recalculate.
	$stmt = sirius_sql_query("select distinct ledger_participant, ledger_account from sirius_ledger_ar $where", array());
	$pairs = array();
	while ($hr = $stmt->fetchAssoc()) { $pairs[] = $hr; }

	$stmt = sirius_sql_query("delete from sirius_ledger_ar $where", array());
	$count = $stmt->rowCount();

	foreach ($pairs as $pair) {
		sirius_ledger_balance_update($pair['ledger_participant'], $pair['ledger_account']);
	}

	global $user;
	sirius_log('smf:assessment', 'purge', "Purged $count interest and LD entries (stage)", '', '', array(), NULL, array('smf_assessment_purge' => array('uid' => $user->uid, 'user_name' => $user->name, 'ts' => time(), 'count' => $count, 'balances' => count($pairs))));

	return array('success' => TRUE, 'msg' => "Deleted $count interest and LD entries and recalculated " . count($pairs) . " balances.");
}
