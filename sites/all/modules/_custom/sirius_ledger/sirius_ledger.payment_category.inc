<?php

/**
 * Category on payments.
 *
 * Every charge and payment in one account (Health Fund - Employee Contributions) carries a category
 * (COBRA, Domestic Partnership, EE Contribution, EE Hours Purchase), so that reports and the Sirius 2
 * migration can separate them. Nothing moves between accounts and no balance changes.
 *
 * Where the category lives:
 * - Payments and manual charges are sirius_payment nodes: field_sirius_payment_category.
 * - Charges posted by a charge plugin have no payment node: ledger_json.category on the A/R entry.
 *
 * To read the category of any A/R entry in the account:
 * 1. If the entry has ledger_json.category, use it.
 * 2. Otherwise, use the category of the payment that the entry references.
 * 3. Otherwise, it is uncategorized.
 *
 * Categories are stored by machine name ("ee_contribution"), not by label.
 */

define('SIRIUS_LEDGER_PAYMENT_CATEGORY_NONE', '_none');

/**
 * The field is created by reverting the grievance_content_types feature. Until that has happened,
 * everything in here degrades to a no-op.
 */

function sirius_ledger_payment_category_enabled() {
	return (bool) field_info_instance('node', 'field_sirius_payment_category', 'sirius_payment');
}

/**
 * Machine name => label. The list is the field's allowed values.
 */

function sirius_ledger_payment_category_options() {
	$field = field_info_field('field_sirius_payment_category');
	if (!$field) { return array(); }
	return list_allowed_values($field);
}

/**
 * The one account whose payments need a category. It is a setting only because the account's node ID
 * differs between sites.
 */

function sirius_ledger_payment_category_account_nid() {
	if (!sirius_ledger_payment_category_enabled()) { return NULL; }
	$account_nid = sirius_domain_variable_get('sirius_ledger_payment_category_account', NULL);
	if (!($account_nid > 0)) { return NULL; }
	return (int) $account_nid;
}

/**
 * Does this payment need a category? Only payments in the configured account do.
 */

function sirius_ledger_payment_category_applies($payment_node) {
	$account_nid = sirius_ledger_payment_category_account_nid();
	if (!$account_nid) { return FALSE; }
	return ($payment_node->field_sirius_ledger_account['und'][0]['target_id'] == $account_nid);
}

function sirius_ledger_payment_category_get($payment_node) {
	$category = $payment_node->field_sirius_payment_category['und'][0]['value'];
	return ($category ? $category : NULL);
}

/**
 * Sets or clears the category on a payment node. Does not save.
 */

function sirius_ledger_payment_category_set(&$payment_node, $category) {
	if ($category) {
		$payment_node->field_sirius_payment_category['und'][0]['value'] = $category;
	} else {
		$payment_node->field_sirius_payment_category = array();
	}
}

function sirius_ledger_payment_category_render($category) {
	if (!$category) { return ''; }
	if ($category == SIRIUS_LEDGER_PAYMENT_CATEGORY_NONE) { return t('Uncategorized'); }
	$options = sirius_ledger_payment_category_options();
	return (isset($options[$category]) ? $options[$category] : $category);
}

function sirius_ledger_payment_category_log($payment_nid, $old_category, $category, $source = NULL) {
	watchdog(
		'sirius_ledger',
		'Category for payment @nid changed from @old to @new@source.',
		array(
			'@nid' => $payment_nid,
			'@old' => ($old_category ? $old_category : '[none]'),
			'@new' => ($category ? $category : '[none]'),
			'@source' => ($source ? " ($source)" : ''),
		),
		WATCHDOG_INFO,
		l(t('view'), 'node/' . $payment_nid . '/sirius_payment_allocate')
	);
}

/**
 * Write ONLY the category for a payment.
 *
 * This deliberately does not go through node_save() or sirius_ledger_payment_update(): those re-save
 * the payment and can reset its allocation and clear its A/R entries. Like
 * sirius_ledger_statement_month_save(), it writes a stub entity carrying just this one field.
 *
 * @param $source
 *   Optional; added to the log line when the change was not made by a person (e.g. which script and rule).
 */

function sirius_ledger_payment_category_save($payment_nid, $category, $source = NULL) {
	if (!sirius_ledger_payment_category_enabled()) {
		return array('success' => FALSE, 'msg' => 'The category field has not been created yet.');
	}
	$options = sirius_ledger_payment_category_options();
	if ($category && !isset($options[$category])) {
		return array('success' => FALSE, 'msg' => 'Please select a valid category.');
	}

	$payment_node = node_load($payment_nid);
	if (!$payment_node || $payment_node->type != 'sirius_payment') {
		return array('success' => FALSE, 'msg' => 'Payment not found.');
	}
	if ($category && !sirius_ledger_payment_category_applies($payment_node)) {
		return array('success' => FALSE, 'msg' => 'Payments in this account do not take a category.');
	}

	$old_category = sirius_ledger_payment_category_get($payment_node);

	// A stub entity carrying only our field: field_attach_update() skips fields that aren't present.
	$stub = new stdClass();
	$stub->nid = $payment_node->nid;
	$stub->vid = $payment_node->vid;
	$stub->type = $payment_node->type;
	sirius_ledger_payment_category_set($stub, $category);

	field_attach_presave('node', $stub);
	field_attach_update('node', $stub);
	entity_get_controller('node')->resetCache(array($payment_node->nid));
	drupal_static_reset('sirius_ledger_payment_category_charges');

	sirius_ledger_payment_category_log($payment_node->nid, $old_category, $category, $source);

	return array('success' => TRUE, 'msg' => 'Category saved.', 'category' => $category, 'old_category' => $old_category);
}

/**
 * Charges in an account by payer, category and month:
 *   payer nid => category => "Y-m" => amount
 *
 * - Plugin charges are read from the stamp on the entry (ledger_json.category).
 * - Manual charges (payment records with a positive entry, e.g. "COBRA Charge") are read from the
 *   category saved on the payment record.
 * - Anything else is under SIRIUS_LEDGER_PAYMENT_CATEGORY_NONE ("Uncategorized").
 *
 * Payments and credits (negative entries on a payment record) are not charges and are left out.
 *
 * @param $payer_nid
 *   Leave empty for every payer in the account.
 */

function sirius_ledger_payment_category_charges($account_nid, $payer_nid = NULL) {
	$cache = &drupal_static(__FUNCTION__, array());
	$cache_key = $account_nid . '|' . ($payer_nid ? $payer_nid : 'all');
	if (isset($cache[$cache_key])) { return $cache[$cache_key]; }

	$sql_args = array(':account_nid' => $account_nid);
	$sql = "select ar.ledger_participant, ar.ledger_ts, ";
	$sql .= "case when rn.type = 'sirius_payment' then pc.field_sirius_payment_category_value ";
	$sql .= "else json_unquote(json_extract(ar.ledger_json, '$.category')) end as category, ";
	$sql .= "sum(ar.ledger_amount) as amt ";
	$sql .= "from sirius_ledger_ar ar ";
	$sql .= "left join node rn on rn.nid = ar.ledger_reference ";
	$sql .= "left join field_data_field_sirius_payment_category pc on pc.entity_type = 'node' and pc.entity_id = rn.nid and pc.deleted = 0 ";
	$sql .= "where ar.ledger_account = :account_nid ";
	if ($payer_nid) {
		$sql .= "and ar.ledger_participant = :payer_nid ";
		$sql_args[':payer_nid'] = $payer_nid;
	}
	$sql .= "and (rn.nid is null or rn.type != 'sirius_payment' or ar.ledger_amount > 0) ";
	$sql .= "group by ar.ledger_participant, ar.ledger_ts, category ";

	$options = sirius_ledger_payment_category_options();
	$charges = array();
	$stmt = sirius_sql_query($sql, $sql_args);
	while ($hr = $stmt->fetchAssoc()) {
		if (!$hr['ledger_ts']) { continue; }
		$category = $hr['category'];
		if (!$category || !isset($options[$category])) { $category = SIRIUS_LEDGER_PAYMENT_CATEGORY_NONE; }
		$ym = date('Y-m', $hr['ledger_ts']);
		$participant_nid = $hr['ledger_participant'];
		if (!isset($charges[$participant_nid][$category][$ym])) { $charges[$participant_nid][$category][$ym] = 0; }
		$charges[$participant_nid][$category][$ym] += $hr['amt'];
	}

	$cache[$cache_key] = $charges;
	return $charges;
}

/**
 * Total charged per category for one payer, from a single payer's slice of
 * sirius_ledger_payment_category_charges(). Categories that net to zero are left out.
 */

function sirius_ledger_payment_category_totals($payer_charges) {
	$totals = array();
	if (!$payer_charges) { return $totals; }
	foreach ($payer_charges as $category => $months) {
		$total = round(array_sum($months), 2);
		if (abs($total) < 0.005) { continue; }
		$totals[$category] = $total;
	}
	return $totals;
}

/**
 * If all of a payer's charges are in one (real) category, that category. Otherwise NULL: no charges,
 * more than one category, or some charges still uncategorized.
 */

function sirius_ledger_payment_category_single($payer_charges) {
	$totals = sirius_ledger_payment_category_totals($payer_charges);
	if (count($totals) != 1) { return NULL; }
	$category = key($totals);
	if ($category == SIRIUS_LEDGER_PAYMENT_CATEGORY_NONE) { return NULL; }
	return $category;
}
