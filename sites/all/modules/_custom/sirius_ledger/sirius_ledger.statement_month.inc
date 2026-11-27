<?php

/**
 * Statement month allocation for payments.
 *
 * Each payment (sirius_payment node) may carry a "statement month": the accrual month that the
 * payment is allocated to. It is stored in field_sirius_statement_month as the first day of the
 * month (e.g. "2026-10-01 00:00:00"), and is passed around in code as a "ym" string ("2026-10").
 *
 * The statement month is informational only. Nothing in here reads or writes sirius_ledger_ar,
 * balances, or allocations.
 */

/**
 * The field is created by reverting the grievance_content_types feature. Until that has happened,
 * everything in here degrades to a no-op.
 */

function sirius_ledger_statement_month_enabled() {
	return (bool) field_info_instance('node', 'field_sirius_statement_month', 'sirius_payment');
}

/**
 * "Defer to S2": the payment has to be split across more than one statement month, which S1 can't
 * express. Staff flag it instead of forcing it into a single (wrong) month; it is then allocated in S2.
 * A payment has either a statement month or the flag, never both.
 */

function sirius_ledger_statement_defer_enabled() {
	return (bool) field_info_instance('node', 'field_sirius_statement_defer', 'sirius_payment');
}

function sirius_ledger_statement_defer_get($payment_node) {
	return ($payment_node->field_sirius_statement_defer['und'][0]['value'] == 'Yes');
}

/**
 * Sets or clears the flag on a payment node. Does not save.
 */

function sirius_ledger_statement_defer_set(&$payment_node, $defer) {
	if ($defer) {
		$payment_node->field_sirius_statement_defer['und'][0]['value'] = 'Yes';
	} else {
		$payment_node->field_sirius_statement_defer = array();
	}
}

/**
 * Write ONLY the "defer to S2" flag for a payment. See sirius_ledger_statement_month_save() for why
 * this doesn't go through node_save().
 */

function sirius_ledger_statement_defer_save($payment_nid, $defer) {
	if (!sirius_ledger_statement_defer_enabled()) {
		return array('success' => FALSE, 'msg' => 'The "Defer to S2" field has not been created yet.');
	}

	$payment_node = node_load($payment_nid);
	if (!$payment_node || $payment_node->type != 'sirius_payment') {
		return array('success' => FALSE, 'msg' => 'Payment not found.');
	}
	if ($defer && sirius_ledger_statement_month_get($payment_node)) {
		return array('success' => FALSE, 'msg' => 'This payment already has a statement month, so it cannot be deferred.');
	}

	$stub = new stdClass();
	$stub->nid = $payment_node->nid;
	$stub->vid = $payment_node->vid;
	$stub->type = $payment_node->type;
	sirius_ledger_statement_defer_set($stub, $defer);

	field_attach_presave('node', $stub);
	field_attach_update('node', $stub);
	entity_get_controller('node')->resetCache(array($payment_node->nid));

	watchdog(
		'sirius_ledger',
		'Payment @nid: "Defer to S2" set to @new.',
		array('@nid' => $payment_node->nid, '@new' => ($defer ? 'Yes' : 'No')),
		WATCHDOG_INFO,
		l(t('view'), 'node/' . $payment_node->nid . '/sirius_payment_allocate')
	);

	return array('success' => TRUE, 'msg' => ($defer ? 'Payment deferred to S2.' : 'Payment is no longer deferred.'));
}

/**
 * What to show for a payment in a "Statement Month" column.
 */

function sirius_ledger_statement_month_render_node($payment_node) {
	$ym = sirius_ledger_statement_month_get($payment_node);
	if ($ym) { return sirius_ledger_statement_month_render($ym); }
	if (sirius_ledger_statement_defer_get($payment_node)) { return t('Deferred to S2'); }
	return '';
}

function sirius_ledger_statement_month_valid($ym) {
	if (!is_string($ym)) { return FALSE; }
	if (!preg_match('/^(\d{4})-(\d{2})$/', $ym, $matches)) { return FALSE; }
	if ($matches[1] < 1900 || $matches[1] > 2200) { return FALSE; }
	if ($matches[2] < 1 || $matches[2] > 12) { return FALSE; }
	return TRUE;
}

/**
 * Returns the payment's statement month as "Y-m", or NULL if it has none.
 */

function sirius_ledger_statement_month_get($payment_node) {
	$value = $payment_node->field_sirius_statement_month['und'][0]['value'];
	if (!$value) { return NULL; }
	$ym = substr($value, 0, 7);
	if (!sirius_ledger_statement_month_valid($ym)) { return NULL; }
	return $ym;
}

/**
 * Sets (or, with an empty $ym, clears) the statement month on a payment node. Does not save.
 */

function sirius_ledger_statement_month_set(&$payment_node, $ym) {
	if (!$ym) {
		$payment_node->field_sirius_statement_month = array();
		return TRUE;
	}
	if (!sirius_ledger_statement_month_valid($ym)) { return FALSE; }
	$payment_node->field_sirius_statement_month['und'][0]['value'] = $ym . '-01 00:00:00';
	return TRUE;
}

function sirius_ledger_statement_month_render($ym) {
	if (!sirius_ledger_statement_month_valid($ym)) { return ''; }
	list ($year, $month) = explode('-', $ym);
	return date('F Y', mktime(12, 0, 0, (int) $month, 1, (int) $year));
}

/**
 * Write ONLY the statement month for a payment.
 *
 * This deliberately does not call node_save() or sirius_ledger_payment_update(): updating a payment
 * re-allocates it, and a full node save fires every node hook. Here we write a single field, so
 * that assigning a month cannot touch the ledger, the allocation flag, or the payment's title.
 */

function sirius_ledger_statement_month_save($payment_nid, $ym) {
	if (!sirius_ledger_statement_month_enabled()) {
		return array('success' => FALSE, 'msg' => 'The statement month field has not been created yet.');
	}
	if ($ym && !sirius_ledger_statement_month_valid($ym)) {
		return array('success' => FALSE, 'msg' => 'Please select a valid month and year.');
	}

	$payment_node = node_load($payment_nid);
	if (!$payment_node || $payment_node->type != 'sirius_payment') {
		return array('success' => FALSE, 'msg' => 'Payment not found.');
	}

	$old_ym = sirius_ledger_statement_month_get($payment_node);

	// A stub entity carrying only our field: field_attach_update() skips fields that aren't present.
	$stub = new stdClass();
	$stub->nid = $payment_node->nid;
	$stub->vid = $payment_node->vid;
	$stub->type = $payment_node->type;
	sirius_ledger_statement_month_set($stub, $ym);
	// A payment has a month or the "defer to S2" flag, never both.
	if ($ym && sirius_ledger_statement_defer_enabled() && sirius_ledger_statement_defer_get($payment_node)) {
		sirius_ledger_statement_defer_set($stub, FALSE);
	}

	field_attach_presave('node', $stub);
	field_attach_update('node', $stub);
	entity_get_controller('node')->resetCache(array($payment_node->nid));
	drupal_static_reset('sirius_ledger_statement_month_charges');

	watchdog(
		'sirius_ledger',
		'Statement month for payment @nid changed from @old to @new.',
		array(
			'@nid' => $payment_node->nid,
			'@old' => ($old_ym ? $old_ym : '[none]'),
			'@new' => ($ym ? $ym : '[none]'),
		),
		WATCHDOG_INFO,
		l(t('view'), 'node/' . $payment_node->nid . '/sirius_payment_allocate')
	);

	return array('success' => TRUE, 'msg' => 'Statement month saved.', 'ym' => $ym, 'old_ym' => $old_ym);
}

/**
 * A month / year picker. Defaults to empty; we never guess a month.
 *
 * Read the submitted value with sirius_ledger_statement_month_element_value().
 */

function sirius_ledger_statement_month_element($default_ym = NULL, $title = NULL) {
	$default_month = $default_year = '';
	if (sirius_ledger_statement_month_valid($default_ym)) {
		list ($default_year, $default_month) = explode('-', $default_ym);
	}

	$month_options = array('' => t('- Month -'));
	for ($i = 1; $i <= 12; ++$i) {
		$month_options[sprintf('%02d', $i)] = date('F', mktime(12, 0, 0, $i, 1, 2000));
	}

	$this_year = (int) date('Y');
	$year_options = array('' => t('- Year -'));
	for ($year = $this_year + 2; $year >= $this_year - 25; --$year) {
		$year_options[(string) $year] = (string) $year;
	}
	if ($default_year && !isset($year_options[$default_year])) {
		$year_options[$default_year] = $default_year;
	}

	$element = array(
		'#type' => 'container',
		'#tree' => TRUE,
		'#attributes' => array('class' => array('container-inline', 'sirius_ledger_statement_month')),
	);
	if ($title) {
		$element['#prefix'] = '<div class="form-item"><label>' . check_plain($title) . '</label>';
		$element['#suffix'] = '</div>';
	}

	$element['month'] = array(
		'#type' => 'select',
		'#title' => t('Statement month'),
		'#title_display' => 'invisible',
		'#options' => $month_options,
		'#default_value' => $default_month,
	);

	$element['year'] = array(
		'#type' => 'select',
		'#title' => t('Statement year'),
		'#title_display' => 'invisible',
		'#options' => $year_options,
		'#default_value' => $default_year,
	);

	return $element;
}

/**
 * Interpret the submitted value of a picker.
 *
 * @return array
 *   'success' => FALSE with a 'msg' if only half of the picker was filled in. Otherwise 'success' =>
 *   TRUE and 'ym' is either "Y-m" or NULL (left empty).
 */

function sirius_ledger_statement_month_element_value($value) {
	$month = $year = '';
	if (is_array($value)) {
		$month = $value['month'];
		$year = $value['year'];
	}

	if (!$month && !$year) { return array('success' => TRUE, 'ym' => NULL); }
	if (!$month || !$year) { return array('success' => FALSE, 'msg' => 'Please select both a month and a year for the statement month.'); }

	$ym = sprintf('%04d-%02d', $year, $month);
	if (!sirius_ledger_statement_month_valid($ym)) { return array('success' => FALSE, 'msg' => 'Please select a valid month and year for the statement month.'); }

	return array('success' => TRUE, 'ym' => $ym);
}

/**
 * For one employer and one account, what has been charged in each month, and how much of it is
 * already covered by payments that have been assigned to that month?
 *
 * - "charges" are the employer's A/R entries that aren't payments, bucketed by the month of the entry.
 * - "assigned" are the employer's payments (not canceled or failed) whose statement month is that month.
 * - "outstanding" is the difference.
 *
 * This is read-only context for the backfill screen.
 *
 * @return array ym => array('charges' => ..., 'assigned' => ..., 'outstanding' => ...), oldest first.
 */

function sirius_ledger_statement_month_charges($payer_nid, $account_nid, $include_manual_charges = FALSE) {
	// $include_manual_charges: for payers that are not employers (members paying their own
	// contributions, COBRA, etc.), a charge is often a hand-entered charge record, which is itself a
	// payment node with a positive entry. Count those as charges too, and only count real payments
	// (negative) as "assigned". Employers are left exactly as before.
	$cache = &drupal_static(__FUNCTION__, array());
	$cache_key = "$payer_nid|$account_nid|" . ($include_manual_charges ? 1 : 0);
	if (isset($cache[$cache_key])) { return $cache[$cache_key]; }

	$months = array();

	// Charges. Group by timestamp in SQL (charges for a month generally share one), and bucket into
	// months in PHP so that the month boundary follows the site's time zone, not the database's.
	$sql = "select ledger_ts, sum(ledger_amount) as amt ";
	$sql .= "from sirius_ledger_ar ";
	$sql .= "left join node reference_node on reference_node.nid = ledger_reference ";
	$sql .= "where ledger_participant = :payer_nid ";
	$sql .= "and ledger_account = :account_nid ";
	if ($include_manual_charges) {
		$sql .= "and (reference_node.nid is null or reference_node.type != 'sirius_payment' or ledger_amount > 0) ";
	} else {
		$sql .= "and (reference_node.nid is null or reference_node.type != 'sirius_payment') ";
	}
	$sql .= "group by ledger_ts ";
	$stmt = sirius_sql_query($sql, array(':payer_nid' => $payer_nid, ':account_nid' => $account_nid));
	while ($hr = $stmt->fetchAssoc()) {
		if (!$hr['ledger_ts']) { continue; }
		$ym = date('Y-m', $hr['ledger_ts']);
		if (!isset($months[$ym])) { $months[$ym] = array('charges' => 0, 'assigned' => 0); }
		$months[$ym]['charges'] += $hr['amt'];
	}

	// Payments already assigned to a month. Payments are stored negative.
	if (sirius_ledger_statement_month_enabled()) {
		$sql = "select field_sirius_statement_month_value as sm, sum(field_sirius_dollar_amt_value) as amt ";
		$sql .= "from node ";
		$sql .= "join field_data_field_sirius_statement_month sm on sm.entity_type = 'node' and sm.entity_id = node.nid and sm.deleted = 0 ";
		$sql .= "join field_data_field_sirius_payer payer on payer.entity_type = 'node' and payer.entity_id = node.nid ";
		$sql .= "join field_data_field_sirius_ledger_account account on account.entity_type = 'node' and account.entity_id = node.nid ";
		$sql .= "left join field_data_field_sirius_dollar_amt amt on amt.entity_type = 'node' and amt.entity_id = node.nid ";
		$sql .= "left join field_data_field_sirius_payment_status status on status.entity_type = 'node' and status.entity_id = node.nid ";
		$sql .= "where node.type = 'sirius_payment' ";
		$sql .= "and payer.field_sirius_payer_target_id = :payer_nid ";
		$sql .= "and account.field_sirius_ledger_account_target_id = :account_nid ";
		$sql .= "and (status.field_sirius_payment_status_value is null or status.field_sirius_payment_status_value not in ('Canceled', 'Failed')) ";
		if ($include_manual_charges) { $sql .= "and amt.field_sirius_dollar_amt_value < 0 "; }
		$sql .= "group by field_sirius_statement_month_value ";
		$stmt = sirius_sql_query($sql, array(':payer_nid' => $payer_nid, ':account_nid' => $account_nid));
		while ($hr = $stmt->fetchAssoc()) {
			$ym = substr($hr['sm'], 0, 7);
			if (!sirius_ledger_statement_month_valid($ym)) { continue; }
			if (!isset($months[$ym])) { $months[$ym] = array('charges' => 0, 'assigned' => 0); }
			$months[$ym]['assigned'] += -1 * $hr['amt'];
		}
	}

	foreach ($months as $ym => $record) {
		$months[$ym]['charges'] = round($record['charges'], 2);
		$months[$ym]['assigned'] = round($record['assigned'], 2);
		$months[$ym]['outstanding'] = round($months[$ym]['charges'] - $months[$ym]['assigned'], 2);
	}
	ksort($months);

	$cache[$cache_key] = $months;
	return $months;
}

/**
 * Tolerances for the "prior-month match" in the Accrual Backfill Queue. Set at
 * sirius/ledger/statement-month/config; used by both the highlight and the filter so that they always agree.
 */

define('SIRIUS_LEDGER_STATEMENT_MONTH_MATCH_NEAR', 5);
define('SIRIUS_LEDGER_STATEMENT_MONTH_MATCH_FAR_PCT', 2);
define('SIRIUS_LEDGER_STATEMENT_MONTH_MATCH_LOOKBACK', 1);
define('SIRIUS_LEDGER_STATEMENT_MONTH_MATCH_LOOKBACK_MAX', 12);

/**
 * How many months before the payment are checked for a match: 1 = just the prior month.
 */

function sirius_ledger_statement_month_match_lookback() {
	$lookback = sirius_domain_variable_get('sirius_ledger_statement_month_match_lookback', SIRIUS_LEDGER_STATEMENT_MONTH_MATCH_LOOKBACK);
	if (!is_numeric($lookback) || $lookback < 1) { return SIRIUS_LEDGER_STATEMENT_MONTH_MATCH_LOOKBACK; }
	return min((int) $lookback, SIRIUS_LEDGER_STATEMENT_MONTH_MATCH_LOOKBACK_MAX);
}

/**
 * The months that a payment dated $ts is checked against: the calendar months before it, nearest
 * first, as "Y-m". How many is the look-back setting.
 *
 * @param $include_own_month
 *   Also check the month of the payment itself, first. Used for payers that are not employers:
 *   members often pay in the same month that they are charged.
 */

function sirius_ledger_statement_month_match_candidates($ts, $include_own_month = FALSE) {
	if (!($ts > 1)) { return array(); }
	$year = (int) date('Y', $ts);
	$month = (int) date('n', $ts);
	$yms = array();
	if ($include_own_month) { $yms[] = sprintf('%04d-%02d', $year, $month); }
	for ($i = 0; $i < sirius_ledger_statement_month_match_lookback(); ++$i) {
		--$month;
		if ($month < 1) { $month = 12; --$year; }
		$yms[] = sprintf('%04d-%02d', $year, $month);
	}
	return $yms;
}

/**
 * @return array
 *   'near' => dollars (yellow), 'far_pct' => percent of the payment amount (red). 0 means "off".
 */

function sirius_ledger_statement_month_match_tolerances() {
	$near = sirius_domain_variable_get('sirius_ledger_statement_month_match_near', SIRIUS_LEDGER_STATEMENT_MONTH_MATCH_NEAR);
	if (!is_numeric($near) || $near < 0) { $near = SIRIUS_LEDGER_STATEMENT_MONTH_MATCH_NEAR; }

	$far_pct = sirius_domain_variable_get('sirius_ledger_statement_month_match_far_pct', SIRIUS_LEDGER_STATEMENT_MONTH_MATCH_FAR_PCT);
	if (!is_numeric($far_pct) || $far_pct < 0) { $far_pct = SIRIUS_LEDGER_STATEMENT_MONTH_MATCH_FAR_PCT; }

	return array('near' => (float) $near, 'far_pct' => (float) $far_pct);
}

/**
 * "5" rather than "5.00", "2.5" rather than "2.50".
 */

function sirius_ledger_statement_month_match_number_render($value) {
	$text = number_format($value, 2);
	if (strpos($text, '.') !== FALSE) { $text = rtrim(rtrim($text, '0'), '.'); }
	return $text;
}

function sirius_ledger_statement_month_match_setting_validate($element, &$form_state) {
	$value = trim($element['#value']);
	if ($value === '') { return; }
	if (!is_numeric($value) || $value < 0) {
		form_error($element, t('%name must be a number, zero or greater.', array('%name' => $element['#title'])));
	}
}
