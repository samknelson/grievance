<?php

/**
 * Accrual Backfill Queue
 *
 * Lists every payment that has no statement month, oldest first, and lets staff assign one inline.
 *
 * This screen only ever writes field_sirius_statement_month (see sirius_ledger_statement_month_save()).
 * It never writes to sirius_ledger_ar and never re-saves or re-allocates a payment.
 */

define('SIRIUS_LEDGER_STATEMENT_MONTH_BACKFILL_LIMIT', 50);

// The payment date: received, falling back to posted. (Aliases are from sirius_ledger_statement_month_backfill_sql().)
define('SIRIUS_LEDGER_STATEMENT_MONTH_BACKFILL_DATE_SQL', 'coalesce(rcvd.field_sirius_datetime_created_value, posted.field_sirius_datetime_value)');

function sirius_ledger_page_statement_month_backfill() {
	if (!sirius_ledger_statement_month_enabled()) {
		return '<p>' . t('The "Statement Month" field has not been created on payments yet. Please revert the "grievance_content_types" feature and clear the cache.') . '</p>';
	}

	drupal_add_css(drupal_get_path('module', 'sirius') . '/css/table.css');
	drupal_add_css(drupal_get_path('module', 'sirius_ledger') . '/css/statement_month_backfill.css');
	drupal_add_js(drupal_get_path('module', 'sirius_ledger') . '/js/statement_month_backfill.js');

	$filters = sirius_ledger_statement_month_backfill_filters();

	$html = '';
	$html .= sirius_ledger_statement_month_backfill_progress_render($filters);

	$filter_form = drupal_get_form('sirius_ledger_statement_month_backfill_filter_form', $filters);
	$html .= drupal_render($filter_form);

	$counts = sirius_ledger_statement_month_backfill_counts($filters);
	$queue_count = ($filters['view'] == 'deferred' ? $counts['deferred'] : $counts['remaining']);
	if ($filters['single_cat']) {
		// Like the match below, this can't be worked out in SQL.
		$single_nids = sirius_ledger_statement_month_backfill_category_single_nids($filters);
		$page = pager_default_initialize(count($single_nids), SIRIUS_LEDGER_STATEMENT_MONTH_BACKFILL_LIMIT);
		$payment_nids = array_slice($single_nids, $page * SIRIUS_LEDGER_STATEMENT_MONTH_BACKFILL_LIMIT, SIRIUS_LEDGER_STATEMENT_MONTH_BACKFILL_LIMIT);
		$html .= '<p class="sirius_ledger_smb_match_count">';
		$html .= format_plural(count($single_nids), '<strong>1</strong> of @total payments on this list is from a payer with charges in only one category.', '<strong>@count</strong> of @total payments on this list are from payers with charges in only one category.', array('@total' => number_format($queue_count)));
		$html .= '</p>';
	} else if ($filters['match']) {
		// The match can't be worked out in SQL, so the whole list is checked and then paged here.
		$match_nids = sirius_ledger_statement_month_backfill_match_nids($filters);
		$page = pager_default_initialize(count($match_nids), SIRIUS_LEDGER_STATEMENT_MONTH_BACKFILL_LIMIT);
		$payment_nids = array_slice($match_nids, $page * SIRIUS_LEDGER_STATEMENT_MONTH_BACKFILL_LIMIT, SIRIUS_LEDGER_STATEMENT_MONTH_BACKFILL_LIMIT);
		$html .= '<p class="sirius_ledger_smb_match_count">';
		$html .= format_plural(count($match_nids), '<strong>1</strong> of @total payments on this list has a match.', '<strong>@count</strong> of @total payments on this list have a match.', array('@total' => number_format($queue_count)));
		$html .= '</p>';
	} else {
		$page = pager_default_initialize($queue_count, SIRIUS_LEDGER_STATEMENT_MONTH_BACKFILL_LIMIT);
		$payment_nids = sirius_ledger_statement_month_backfill_search($filters, $page * SIRIUS_LEDGER_STATEMENT_MONTH_BACKFILL_LIMIT, SIRIUS_LEDGER_STATEMENT_MONTH_BACKFILL_LIMIT);
	}

	if (!$payment_nids) {
		if ($filters['match'] || $filters['single_cat']) {
			// The count line above already says so.
		} else if ($filters['view'] == 'category') {
			if ($counts['total']) {
				$html .= '<p><strong>' . t('Every payment matching these filters has a category.') . '</strong></p>';
			} else {
				$html .= '<p>' . t('No payments match these filters.') . '</p>';
			}
		} else if ($filters['view'] == 'deferred') {
			$html .= '<p>' . t('No payments matching these filters are deferred to S2.') . '</p>';
		} else if ($counts['total']) {
			$html .= '<p><strong>' . t('Every payment matching these filters has a statement month or is deferred to S2.') . '</strong></p>';
		} else {
			$html .= '<p>' . t('No payments match these filters.') . '</p>';
		}
		return $html;
	}

	$queue_form = drupal_get_form('sirius_ledger_statement_month_backfill_form', $filters, $payment_nids);
	$html .= drupal_render($queue_form);
	$html .= theme('pager');

	return $html;
}

/**
 * Filters live in the query string, so that they survive paging and saving.
 */

function sirius_ledger_statement_month_backfill_filters() {
	$filters = array();

	$filters['payer_type'] = 'employer';
	if (in_array($_GET['payer_type'], array('employer', 'other', 'all'))) { $filters['payer_type'] = $_GET['payer_type']; }

	if (is_numeric($_GET['payer_nid']) && $_GET['payer_nid'] > 0) { $filters['payer_nid'] = (int) $_GET['payer_nid']; }

	foreach (array('date_min', 'date_max') as $key) {
		if (is_string($_GET[$key]) && preg_match('/^\d{4}-\d{2}-\d{2}$/', $_GET[$key])) { $filters[$key] = $_GET[$key]; }
	}

	foreach (array('amt_min', 'amt_max') as $key) {
		if (is_string($_GET[$key]) && is_numeric($_GET[$key])) { $filters[$key] = (float) $_GET[$key]; }
	}

	// Multi-select filters arrive as arrays of node / term IDs.
	foreach (array('account_nids', 'payment_type_tids') as $key) {
		if (!is_array($_GET[$key])) { continue; }
		$ids = array();
		foreach ($_GET[$key] as $id) {
			if (is_scalar($id) && is_numeric($id) && $id > 0) { $ids[(int) $id] = (int) $id; }
		}
		if ($ids) { $filters[$key] = array_values($ids); }
	}

	if (is_string($_GET['memo']) && strlen(trim($_GET['memo']))) { $filters['memo'] = substr(trim($_GET['memo']), 0, 100); }

	if ($_GET['include_closed']) { $filters['include_closed'] = 1; }

	// Which list: payments that still need a month (the default), or the ones deferred to S2.
	$filters['view'] = 'todo';
	if ($_GET['view'] == 'deferred' && sirius_ledger_statement_defer_enabled()) { $filters['view'] = 'deferred'; }

	// Only payments whose amount is close to what was charged for the prior month.
	if (in_array($_GET['match'], array('any', 'near', 'exact'), TRUE)) { $filters['match'] = $_GET['match']; }

	// The third list: payments in the one account that takes a category, that don't have one yet.
	// Those payers are mostly workers, so this list defaults to all payers.
	if ($_GET['view'] == 'category' && sirius_ledger_payment_category_account_nid()) {
		$filters['view'] = 'category';
		if (!in_array($_GET['payer_type'], array('employer', 'other', 'all'))) { $filters['payer_type'] = 'all'; }
		unset($filters['account_nids']);
		unset($filters['match']);
		if ($_GET['single_cat']) { $filters['single_cat'] = 1; }
	}

	return $filters;
}

/**
 * Everything from "from" through "where" for the queue. Shared by the list, the counts, and the
 * employer dropdown so that they always agree.
 *
 * @param $skip
 *   Filters to leave out (the employer dropdown must not be narrowed by the selected employer).
 */

function sirius_ledger_statement_month_backfill_sql($filters, &$sql_args, $skip = array()) {
	$domain_nid = sirius_domain_nid();

	$sql = "from node ";
	$sql .= "left join field_data_field_sirius_domain dom on dom.entity_type = 'node' and dom.entity_id = node.nid ";
	$sql .= "left join field_data_field_sirius_payer payer on payer.entity_type = 'node' and payer.entity_id = node.nid ";
	$sql .= "left join node payer_node on payer_node.nid = payer.field_sirius_payer_target_id ";
	$sql .= "left join field_data_field_sirius_dollar_amt amt on amt.entity_type = 'node' and amt.entity_id = node.nid ";
	$sql .= "left join field_data_field_sirius_payment_status status on status.entity_type = 'node' and status.entity_id = node.nid ";
	$sql .= "left join field_data_field_sirius_datetime_created rcvd on rcvd.entity_type = 'node' and rcvd.entity_id = node.nid ";
	$sql .= "left join field_data_field_sirius_datetime posted on posted.entity_type = 'node' and posted.entity_id = node.nid ";
	$sql .= "left join field_data_field_sirius_ledger_account account on account.entity_type = 'node' and account.entity_id = node.nid ";
	$sql .= "left join field_data_field_sirius_payment_type ptype on ptype.entity_type = 'node' and ptype.entity_id = node.nid ";
	$sql .= "left join field_data_field_sirius_notes notes on notes.entity_type = 'node' and notes.entity_id = node.nid ";
	$sql .= "left join field_data_field_sirius_statement_month sm on sm.entity_type = 'node' and sm.entity_id = node.nid and sm.deleted = 0 ";
	if (sirius_ledger_statement_defer_enabled()) {
		$sql .= "left join field_data_field_sirius_statement_defer df on df.entity_type = 'node' and df.entity_id = node.nid and df.deleted = 0 ";
	}
	if (sirius_ledger_payment_category_enabled()) {
		$sql .= "left join field_data_field_sirius_payment_category cat on cat.entity_type = 'node' and cat.entity_id = node.nid and cat.deleted = 0 ";
	}
	$sql .= "where node.type = 'sirius_payment' ";
	// A record with no amount, or $0.00, is an empty shell (created and never filled in). There is
	// nothing to allocate or categorize, so it is never listed or counted on any of the lists.
	$sql .= "and abs(amt.field_sirius_dollar_amt_value) > 0 ";

	if ($domain_nid) {
		$sql .= "and dom.field_sirius_domain_target_id = :domain_nid ";
		$sql_args[':domain_nid'] = $domain_nid;
	} else {
		$sql .= "and dom.field_sirius_domain_target_id is null ";
	}

	if ($filters['payer_type'] == 'employer') {
		$sql .= "and payer_node.type = 'grievance_shop' ";
	} else if ($filters['payer_type'] == 'other') {
		$sql .= "and (payer_node.type is null or payer_node.type != 'grievance_shop') ";
	}

	if (!$filters['include_closed']) {
		$sql .= "and (status.field_sirius_payment_status_value is null or status.field_sirius_payment_status_value not in ('Canceled', 'Failed')) ";
	}

	if ($filters['payer_nid'] && !in_array('payer_nid', $skip)) {
		$sql .= "and payer.field_sirius_payer_target_id = :payer_nid ";
		$sql_args[':payer_nid'] = $filters['payer_nid'];
	}

	if ($filters['account_nids']) {
		$sql .= "and account.field_sirius_ledger_account_target_id in (:account_nids) ";
		$sql_args[':account_nids'] = $filters['account_nids'];
	}

	if ($filters['payment_type_tids']) {
		$sql .= "and ptype.field_sirius_payment_type_tid in (:payment_type_tids) ";
		$sql_args[':payment_type_tids'] = $filters['payment_type_tids'];
	}

	// The payment date is the received date, falling back to the posted date. Both are stored in UTC.
	if ($filters['date_min']) {
		$sql .= "and " . SIRIUS_LEDGER_STATEMENT_MONTH_BACKFILL_DATE_SQL . " >= :date_min ";
		$sql_args[':date_min'] = gmdate('Y-m-d H:i:s', strtotime($filters['date_min'] . ' 00:00:00'));
	}
	if ($filters['date_max']) {
		$sql .= "and " . SIRIUS_LEDGER_STATEMENT_MONTH_BACKFILL_DATE_SQL . " <= :date_max ";
		$sql_args[':date_max'] = gmdate('Y-m-d H:i:s', strtotime($filters['date_max'] . ' 23:59:59'));
	}

	// Payments are stored negative; filter on the amount that staff see.
	if (isset($filters['amt_min'])) {
		$sql .= "and abs(amt.field_sirius_dollar_amt_value) >= :amt_min ";
		$sql_args[':amt_min'] = $filters['amt_min'];
	}
	if (isset($filters['amt_max'])) {
		$sql .= "and abs(amt.field_sirius_dollar_amt_value) <= :amt_max ";
		$sql_args[':amt_max'] = $filters['amt_max'];
	}

	if ($filters['memo']) {
		$sql .= "and notes.field_sirius_notes_value like :memo ";
		$sql_args[':memo'] = '%' . db_like($filters['memo']) . '%';
	}

	return $sql;
}

/**
 * SQL for "is deferred to S2": no statement month, and flagged. (A month always wins over the flag.)
 */

function sirius_ledger_statement_month_backfill_deferred_sql() {
	if (!sirius_ledger_statement_defer_enabled()) { return "1 = 0"; }
	return "(sm.entity_id is null and df.field_sirius_statement_defer_value = 'Yes')";
}

/**
 * SQL for "is in the one account that takes a category".
 */

function sirius_ledger_statement_month_backfill_category_account_sql() {
	$account_nid = sirius_ledger_payment_category_account_nid();
	if (!$account_nid) { return "1 = 0"; }
	return "account.field_sirius_ledger_account_target_id = " . ((int) $account_nid);
}

/**
 * The extra "where" clause that picks out the list being shown: payments that still need a month,
 * or payments that are deferred to S2.
 */

function sirius_ledger_statement_month_backfill_view_sql($filters) {
	if ($filters['view'] == 'category') {
		return "and " . sirius_ledger_statement_month_backfill_category_account_sql() . " and cat.entity_id is null ";
	}
	if ($filters['view'] == 'deferred') {
		return "and " . sirius_ledger_statement_month_backfill_deferred_sql() . " ";
	}
	// Spelled out rather than "not deferred": most payments have no flag row at all, and "not NULL"
	// would drop them.
	$sql = "and sm.entity_id is null ";
	if (sirius_ledger_statement_defer_enabled()) {
		$sql .= "and (df.field_sirius_statement_defer_value is null or df.field_sirius_statement_defer_value != 'Yes') ";
	}
	return $sql;
}

/**
 * The queue itself: payments with no statement month (and not deferred), oldest first.
 */

function sirius_ledger_statement_month_backfill_search($filters, $offset, $limit) {
	$sql_args = array();
	$sql = "select node.nid ";
	$sql .= sirius_ledger_statement_month_backfill_sql($filters, $sql_args);
	$sql .= sirius_ledger_statement_month_backfill_view_sql($filters);
	$sql .= "order by " . SIRIUS_LEDGER_STATEMENT_MONTH_BACKFILL_DATE_SQL . ", node.nid ";
	$sql .= "limit " . ((int) $limit) . " offset " . ((int) $offset) . " ";

	$stmt = sirius_sql_query($sql, $sql_args);
	$payment_nids = array();
	while ($hr = $stmt->fetchAssoc()) { $payment_nids[] = $hr['nid']; }
	return $payment_nids;
}

/**
 * The "prior-month match" filter: every payment on the list (all pages, oldest first) whose amount
 * is close enough to what its employer was charged for one of the months before the payment.
 *
 * This applies exactly the same rule as the highlight in the "Outstanding Statement Charges" column
 * (sirius_ledger_statement_month_match_candidates() and ..._backfill_match()), but works from two bulk
 * queries rather than loading every payment.
 */

function sirius_ledger_statement_month_backfill_match_nids($filters) {
	$tiers = array('exact' => array('exact'), 'near' => array('exact', 'near'), 'any' => array('exact', 'near', 'far'));
	$want = $tiers[$filters['match']];
	if (!$want) { return array(); }

	$sql_args = array();
	$sql = "select node.nid, ";
	$sql .= "payer.field_sirius_payer_target_id as payer_nid, ";
	$sql .= "account.field_sirius_ledger_account_target_id as account_nid, ";
	$sql .= "amt.field_sirius_dollar_amt_value as amt, ";
	$sql .= "payer_node.type as payer_node_type, ";
	$sql .= "posted.field_sirius_datetime_value as posted, ";
	$sql .= "rcvd.field_sirius_datetime_created_value as rcvd ";
	$sql .= sirius_ledger_statement_month_backfill_sql($filters, $sql_args);
	$sql .= sirius_ledger_statement_month_backfill_view_sql($filters);
	$sql .= "order by " . SIRIUS_LEDGER_STATEMENT_MONTH_BACKFILL_DATE_SQL . ", node.nid ";

	$stmt = sirius_sql_query($sql, $sql_args);
	$candidates = array();
	$payer_nids = array();
	while ($hr = $stmt->fetchAssoc()) {
		if (isset($candidates[$hr['nid']])) { continue; }
		if (!$hr['payer_nid'] || !$hr['account_nid']) { continue; }

		// Posted date, else received. Both are stored in UTC; the month is taken in the site's time zone.
		$date = ($hr['posted'] ? $hr['posted'] : $hr['rcvd']);
		if (!$date) { continue; }
		$ts = strtotime($date . ' UTC');
		if (!($ts > 1)) { continue; }
		// Same rule as the charges column: payers that aren't employers are also checked against the
		// payment's own month, and their hand-entered charge records count as charges.
		$hr['is_employer'] = ($hr['payer_node_type'] == 'grievance_shop');
		$hr['yms'] = sirius_ledger_statement_month_match_candidates($ts, !$hr['is_employer']);

		$candidates[$hr['nid']] = $hr;
		$payer_nids[$hr['payer_nid']] = $hr['payer_nid'];
	}
	if (!$candidates) { return array(); }

	$charges = sirius_ledger_statement_month_backfill_charges_bulk(array_values($payer_nids));

	$payment_nids = array();
	foreach ($candidates as $payment_nid => $hr) {
		// Any one of the look-back months matching is enough.
		foreach ($hr['yms'] as $ym) {
			if (!isset($charges[$hr['payer_nid']][$hr['account_nid']][$ym])) { continue; }
			$charged = $charges[$hr['payer_nid']][$hr['account_nid']][$ym]['base'];
			if (!$hr['is_employer']) { $charged += $charges[$hr['payer_nid']][$hr['account_nid']][$ym]['manual']; }
			$match = sirius_ledger_statement_month_backfill_match(round(abs($hr['amt']), 2), round($charged, 2));
			if ($match && in_array($match['tier'], $want)) { $payment_nids[] = $payment_nid; break; }
		}
	}
	return $payment_nids;
}

/**
 * Charges by month for many payers at once:
 *   payer nid => account nid => "Y-m" => array('base' => amount, 'manual' => amount)
 * The same charges as sirius_ledger_statement_month_charges(), without the "assigned" side. 'manual'
 * is hand-entered charge records, which only count for payers that are not employers.
 */

function sirius_ledger_statement_month_backfill_charges_bulk($payer_nids) {
	$charges = array();
	foreach (array_chunk($payer_nids, 500) as $chunk) {
		$sql = "select ledger_participant, ledger_account, ledger_ts, ";
		$sql .= "case when reference_node.type = 'sirius_payment' then 1 else 0 end as is_manual, ";
		$sql .= "sum(ledger_amount) as amt ";
		$sql .= "from sirius_ledger_ar ";
		$sql .= "left join node reference_node on reference_node.nid = ledger_reference ";
		$sql .= "where ledger_participant in (:payer_nids) ";
		$sql .= "and (reference_node.nid is null or reference_node.type != 'sirius_payment' or ledger_amount > 0) ";
		$sql .= "group by ledger_participant, ledger_account, ledger_ts, is_manual ";
		$stmt = sirius_sql_query($sql, array(':payer_nids' => $chunk));
		while ($hr = $stmt->fetchAssoc()) {
			if (!$hr['ledger_ts']) { continue; }
			$ym = date('Y-m', $hr['ledger_ts']);
			$payer_nid = $hr['ledger_participant'];
			$account_nid = $hr['ledger_account'];
			if (!isset($charges[$payer_nid][$account_nid][$ym])) { $charges[$payer_nid][$account_nid][$ym] = array('base' => 0, 'manual' => 0); }
			$charges[$payer_nid][$account_nid][$ym][($hr['is_manual'] ? 'manual' : 'base')] += $hr['amt'];
		}
	}
	return $charges;
}

/**
 * The "payer has charges in only one category" filter: every payment on the category list (all
 * pages, oldest first) whose payer's charges in the account are all in one category.
 */

function sirius_ledger_statement_month_backfill_category_single_nids($filters) {
	$account_nid = sirius_ledger_payment_category_account_nid();
	if (!$account_nid) { return array(); }

	$sql_args = array();
	$sql = "select node.nid, payer.field_sirius_payer_target_id as payer_nid ";
	$sql .= sirius_ledger_statement_month_backfill_sql($filters, $sql_args);
	$sql .= sirius_ledger_statement_month_backfill_view_sql($filters);
	$sql .= "order by " . SIRIUS_LEDGER_STATEMENT_MONTH_BACKFILL_DATE_SQL . ", node.nid ";
	$stmt = sirius_sql_query($sql, $sql_args);

	$charges = sirius_ledger_payment_category_charges($account_nid);

	$payment_nids = array();
	while ($hr = $stmt->fetchAssoc()) {
		if (!$hr['payer_nid'] || !isset($charges[$hr['payer_nid']])) { continue; }
		if (!sirius_ledger_payment_category_single($charges[$hr['payer_nid']])) { continue; }
		$payment_nids[$hr['nid']] = $hr['nid'];
	}
	return array_values($payment_nids);
}

function sirius_ledger_statement_month_backfill_counts($filters) {
	// The category list counts only payments in the one account that takes a category.
	if ($filters['view'] == 'category') {
		$sql_args = array();
		$sql = "select count(distinct node.nid) as total, count(distinct cat.entity_id) as allocated ";
		$sql .= sirius_ledger_statement_month_backfill_sql($filters, $sql_args);
		$sql .= "and " . sirius_ledger_statement_month_backfill_category_account_sql() . " ";
		$hr = sirius_sql_query($sql, $sql_args)->fetchAssoc();
		$counts = array('total' => (int) $hr['total'], 'allocated' => (int) $hr['allocated'], 'deferred' => 0);
		$counts['remaining'] = $counts['total'] - $counts['allocated'];
		return $counts;
	}

	$sql_args = array();
	$sql = "select count(distinct node.nid) as total, ";
	$sql .= "count(distinct sm.entity_id) as allocated, ";
	$sql .= "count(distinct case when " . sirius_ledger_statement_month_backfill_deferred_sql() . " then node.nid end) as deferred ";
	$sql .= sirius_ledger_statement_month_backfill_sql($filters, $sql_args);
	$hr = sirius_sql_query($sql, $sql_args)->fetchAssoc();

	$counts = array();
	$counts['total'] = (int) $hr['total'];
	$counts['allocated'] = (int) $hr['allocated'];
	$counts['deferred'] = (int) $hr['deferred'];
	$counts['remaining'] = $counts['total'] - $counts['allocated'] - $counts['deferred'];
	return $counts;
}

/**
 * Employers that still have payments in the queue, with how many.
 */

function sirius_ledger_statement_month_backfill_payer_options($filters) {
	$sql_args = array();
	$sql = "select payer_node.nid, payer_node.title, count(distinct node.nid) as c ";
	$sql .= sirius_ledger_statement_month_backfill_sql($filters, $sql_args, array('payer_nid'));
	$sql .= sirius_ledger_statement_month_backfill_view_sql($filters);
	$sql .= "and payer_node.nid is not null ";
	$sql .= "group by payer_node.nid, payer_node.title ";
	$sql .= "order by payer_node.title ";

	$stmt = sirius_sql_query($sql, $sql_args);
	$options = array();
	while ($hr = $stmt->fetchAssoc()) {
		$options[$hr['nid']] = $hr['title'] . ' (' . $hr['c'] . ')';
	}
	return $options;
}

function sirius_ledger_statement_month_backfill_progress_render($filters) {
	$counts = sirius_ledger_statement_month_backfill_counts($filters);

	$pct = 100;
	if ($counts['total']) { $pct = floor(100 * ($counts['allocated'] + $counts['deferred']) / $counts['total']); }

	$html = '<div id="sirius_ledger_smb_progress" class="sirius_ledger_smb_progress">';
	$html .= '<div class="sirius_ledger_smb_progress_text">';
	if ($filters['view'] == 'category') {
		$html .= t(
			'<strong>@allocated of @total</strong> payments categorized. <strong>@remaining</strong> remaining (@pct% done).',
			array(
				'@allocated' => number_format($counts['allocated']),
				'@total' => number_format($counts['total']),
				'@pct' => $pct,
				'@remaining' => number_format($counts['remaining']),
			)
		);
	} else $html .= t(
		'<strong>@allocated of @total</strong> payments allocated. <strong>@deferred</strong> deferred to S2. <strong>@remaining</strong> remaining (@pct% done).',
		array(
			'@allocated' => number_format($counts['allocated']),
			'@deferred' => number_format($counts['deferred']),
			'@total' => number_format($counts['total']),
			'@pct' => $pct,
			'@remaining' => number_format($counts['remaining']),
		)
	);
	$html .= '</div>';
	$html .= '<div class="sirius_ledger_smb_progress_bar"><div class="sirius_ledger_smb_progress_fill" style="width: ' . $pct . '%;"></div></div>';
	$html .= '</div>';
	return $html;
}

/**
 * Filter form. Submitting it just redirects back to the page with the filters in the query string.
 */

function sirius_ledger_statement_month_backfill_filter_form($form, &$form_state, $filters) {
	$form['filters'] = array(
		'#type' => 'fieldset',
		'#title' => t('Filters'),
		'#collapsible' => TRUE,
		'#collapsed' => FALSE,
		'#attributes' => array('class' => array('sirius_ledger_smb_filters')),
	);

	$view_options = array('todo' => t('Payments that need a statement month'));
	if (sirius_ledger_statement_defer_enabled()) { $view_options['deferred'] = t('Payments deferred to S2'); }
	if (sirius_ledger_payment_category_account_nid()) { $view_options['category'] = t('Payments that need a category'); }
	if (count($view_options) > 1) {
		$form['filters']['view'] = array(
			'#type' => 'select',
			'#title' => t('Show'),
			'#options' => $view_options,
			'#default_value' => $filters['view'],
		);
	}

	$form['filters']['payer_type'] = array(
		'#type' => 'select',
		'#title' => t('Payments From'),
		'#options' => array(
			'employer' => t('Employers'),
			'other' => t('Everyone else (workers, etc.)'),
			'all' => t('All payers'),
		),
		'#default_value' => $filters['payer_type'],
	);

	if ($filters['payer_type'] == 'employer') {
		$payer_options = sirius_ledger_statement_month_backfill_payer_options($filters);
		if ($filters['payer_nid'] && !isset($payer_options[$filters['payer_nid']])) {
			$payer_options[$filters['payer_nid']] = sirius_node_title($filters['payer_nid']) . ' (0)';
		}
		$form['filters']['payer_nid'] = array(
			'#type' => 'select',
			'#title' => t('Employer'),
			'#options' => array('' => t('-- All employers --')) + $payer_options,
			'#default_value' => $filters['payer_nid'],
			'#description' => t('Number of payments still to allocate is shown in parentheses.'),
		);
	}

	// The category list is always one account.
	$account_options = sirius_ledger_account_list();
	if ($account_options && $filters['view'] != 'category') {
		$form['filters']['account_nids'] = array(
			'#type' => 'select',
			'#multiple' => TRUE,
			'#title' => t('Account'),
			'#options' => $account_options,
			'#default_value' => ($filters['account_nids'] ? $filters['account_nids'] : array()),
			'#size' => min(6, max(2, count($account_options))),
			'#description' => t('Select one or more. Leave empty for all accounts.'),
		);
	}

	$payment_type_options = sirius_taxonomy_load('sirius_payment_type', 'tid', 'name');
	if ($payment_type_options) {
		$form['filters']['payment_type_tids'] = array(
			'#type' => 'select',
			'#multiple' => TRUE,
			'#title' => t('Payment Type'),
			'#options' => $payment_type_options,
			'#default_value' => ($filters['payment_type_tids'] ? $filters['payment_type_tids'] : array()),
			'#size' => min(6, max(2, count($payment_type_options))),
			'#description' => t('Select one or more. Leave empty for all types.'),
		);
	}

	$form['filters']['date_min'] = array(
		'#type' => 'date_popup',
		'#title' => t('Payment Date From'),
		'#date_format' => 'm/d/Y',
		'#default_value' => ($filters['date_min'] ? $filters['date_min'] . ' 00:00:00' : NULL),
		'#attributes' => array('autocomplete' => 'off'),
	);

	$form['filters']['date_max'] = array(
		'#type' => 'date_popup',
		'#title' => t('Payment Date To'),
		'#date_format' => 'm/d/Y',
		'#default_value' => ($filters['date_max'] ? $filters['date_max'] . ' 00:00:00' : NULL),
		'#attributes' => array('autocomplete' => 'off'),
	);

	$form['filters']['amt_min'] = array(
		'#type' => 'textfield',
		'#title' => t('Minimum Amount'),
		'#size' => 8,
		'#default_value' => (isset($filters['amt_min']) ? $filters['amt_min'] : ''),
	);

	$form['filters']['amt_max'] = array(
		'#type' => 'textfield',
		'#title' => t('Maximum Amount'),
		'#size' => 8,
		'#default_value' => (isset($filters['amt_max']) ? $filters['amt_max'] : ''),
	);

	$form['filters']['memo'] = array(
		'#type' => 'textfield',
		'#title' => t('Memo Contains'),
		'#size' => 20,
		'#default_value' => $filters['memo'],
	);

	$tolerances = sirius_ledger_statement_month_match_tolerances();
	$lookback = sirius_ledger_statement_month_match_lookback();
	$form['filters']['match'] = array(
		'#type' => 'select',
		'#title' => ($lookback > 1 ? t('Match in Prior @count Months', array('@count' => $lookback)) : t('Prior-Month Match')),
		'#options' => array(
			'' => t('-- All payments --'),
			'exact' => t('Exact matches only (green)'),
			'near' => t('Exact or within $@amt (green, yellow)', array('@amt' => sirius_ledger_statement_month_match_number_render($tolerances['near']))),
			'any' => t('Any match, up to @pct% of the payment (green, yellow, red)', array('@pct' => sirius_ledger_statement_month_match_number_render($tolerances['far_pct']))),
		),
		'#default_value' => $filters['match'],
		'#description' => format_plural($lookback,
			'Only payments whose amount is close to what the payer was charged for the month before the payment. <a href="@url">Change the settings</a>.',
			'Only payments whose amount is close to what the payer was charged for any of the @count months before the payment. <a href="@url">Change the settings</a>.',
			array('@url' => url('sirius/ledger/statement-month/config'))
		),
	);

	// The category list has its own shortcut filter instead of the amount match.
	if ($filters['view'] == 'category') {
		unset($form['filters']['match']);
		$form['filters']['single_cat'] = array(
			'#type' => 'checkbox',
			'#title' => t('Payer has charges in only one category'),
			'#default_value' => $filters['single_cat'],
			'#description' => t('Only payments from payers whose charges in this account are all in one category. Nothing is filled in for you: click the category in the "Charges by Category" column, then Save.'),
		);
	}

	$form['filters']['include_closed'] = array(
		'#type' => 'checkbox',
		'#title' => t('Include canceled and failed payments'),
		'#default_value' => $filters['include_closed'],
	);

	$form['filters']['submit'] = array(
		'#type' => 'submit',
		'#value' => t('Apply Filters'),
	);

	$form['filters']['reset'] = array(
		'#markup' => l(t('Reset'), current_path(), array('attributes' => array('class' => array('tool-button')))),
	);

	return $form;
}

function sirius_ledger_statement_month_backfill_filter_form_validate($form, &$form_state) {
	foreach (array('amt_min', 'amt_max') as $key) {
		$value = trim(preg_replace('/[\$\,]/', '', $form_state['values'][$key]));
		if ($value !== '' && !is_numeric($value)) {
			form_set_error($key, t('Please enter a number.'));
		}
	}
}

function sirius_ledger_statement_month_backfill_filter_form_submit($form, &$form_state) {
	$values = $form_state['values'];
	$query = array();

	// The category list defaults to all payers and the other lists to employers. When switching
	// between them, drop the payer filters so that the new list starts from its own default.
	$old_view = $form_state['build_info']['args'][0]['view'];
	$new_view = ($values['view'] ? $values['view'] : 'todo');
	if (($old_view == 'category') == ($new_view == 'category')) {
		$payer_type_default = ($new_view == 'category' ? 'all' : 'employer');
		if ($values['payer_type'] && $values['payer_type'] != $payer_type_default) { $query['payer_type'] = $values['payer_type']; }
		if ($values['payer_type'] == 'employer' && $values['payer_nid']) { $query['payer_nid'] = $values['payer_nid']; }
	}

	// date_popup gives us "Y-m-d" (possibly followed by a time).
	foreach (array('date_min', 'date_max') as $key) {
		if ($values[$key] && is_string($values[$key])) { $query[$key] = substr($values[$key], 0, 10); }
	}

	foreach (array('amt_min', 'amt_max') as $key) {
		$value = trim(preg_replace('/[\$\,]/', '', $values[$key]));
		if ($value !== '') { $query[$key] = abs($value); }
	}

	foreach (array('account_nids', 'payment_type_tids') as $key) {
		if (!is_array($values[$key])) { continue; }
		$ids = array_values(array_filter($values[$key]));
		if ($ids) { $query[$key] = $ids; }
	}

	if (strlen(trim($values['memo']))) { $query['memo'] = trim($values['memo']); }
	if ($values['include_closed']) { $query['include_closed'] = 1; }
	if (in_array($new_view, array('deferred', 'category'))) { $query['view'] = $new_view; }
	if ($values['match'] && $new_view != 'category') { $query['match'] = $values['match']; }
	if ($values['single_cat'] && $new_view == 'category') { $query['single_cat'] = 1; }

	$form_state['redirect'] = array(current_path(), array('query' => $query));
}

/**
 * The queue form. One row per payment, each with its own month picker and "Save" button.
 *
 * The list of payments is pinned in $form_state when the page is first built, so that a row keeps
 * its place (and shows as "assigned") after it is saved inline, rather than vanishing mid-page.
 */

function sirius_ledger_statement_month_backfill_form($form, &$form_state, $filters, $payment_nids) {
	if (!isset($form_state['smb_payment_nids'])) { $form_state['smb_payment_nids'] = $payment_nids; }
	$payment_nids = $form_state['smb_payment_nids'];
	$form_state['smb_filters'] = $filters;

	$form['#tree'] = TRUE;
	$form['#attributes']['class'][] = 'sirius_ledger_smb_form';

	$header = array(
		t('Payer'),
		t('Payment Date'),
		t('Amount'),
		t('Memo'),
		($filters['view'] == 'category' ? t('Status') : t('Allocation Status')),
		($filters['view'] == 'category' ? t('Charges by Category') : t('Outstanding Statement Charges')),
		($filters['view'] == 'category' ? t('Category') : t('Statement Month')),
	);
	$html = '<table class="sirius_table sirius_ledger_smb_table"><thead><tr>';
	foreach ($header as $cell) { $html .= '<th>' . $cell . '</th>'; }
	$html .= '</tr></thead><tbody>';
	$form['table_open'] = array('#markup' => $html);

	$count = 0;
	foreach ($payment_nids as $payment_nid) {
		$payment_node = node_load($payment_nid);
		if (!$payment_node || $payment_node->type != 'sirius_payment') { continue; }
		++$count;
		$ym = sirius_ledger_statement_month_get($payment_node);

		$cells = sirius_ledger_statement_month_backfill_row($payment_node, $filters['view']);
		$class = (($count % 2) ? 'odd' : 'even');
		$html = '<tr class="' . $class . '">';
		foreach ($cells as $cell) { $html .= '<td>' . $cell . '</td>'; }
		$html .= '<td>';
		$form['rows'][$payment_nid]['cells'] = array('#markup' => $html);

		$form['rows'][$payment_nid]['action'] = array(
			'#type' => 'container',
			'#attributes' => array(
				'id' => 'sirius_ledger_smb_action_' . $payment_nid,
				'class' => array('sirius_ledger_smb_action'),
			),
		);

		$ajax = array(
			'callback' => 'sirius_ledger_statement_month_backfill_form_ajax',
			'progress' => array('type' => 'throbber', 'message' => NULL),
		);

		if ($filters['view'] == 'category') {
			$category = sirius_ledger_payment_category_get($payment_node);
			if ($category) {
				$form['rows'][$payment_nid]['action']['assigned'] = array(
					'#markup' => '<span class="sirius_ledger_smb_assigned">' . t('Category: @category', array('@category' => sirius_ledger_payment_category_render($category))) . '</span>',
				);
			} else {
				// Starts empty; a category is never guessed.
				$form['rows'][$payment_nid]['action']['category'] = array(
					'#type' => 'select',
					'#options' => array('' => t('-- Select --')) + sirius_ledger_payment_category_options(),
				);
				$form['rows'][$payment_nid]['action']['save'] = array(
					'#type' => 'submit',
					'#value' => t('Save'),
					'#name' => 'smb_category_' . $payment_nid,
					'#smb_payment_nid' => $payment_nid,
					'#smb_op' => 'category',
					'#ajax' => $ajax,
				);
			}
		} else if ($ym) {
			$form['rows'][$payment_nid]['action']['assigned'] = array(
				'#markup' => '<span class="sirius_ledger_smb_assigned">' . t('Assigned: @month', array('@month' => sirius_ledger_statement_month_render($ym))) . '</span>',
			);
		} else if (sirius_ledger_statement_defer_get($payment_node)) {
			$form['rows'][$payment_nid]['action']['deferred'] = array(
				'#markup' => '<span class="sirius_ledger_smb_deferred">' . t('Deferred to S2') . '</span> ',
			);
			$form['rows'][$payment_nid]['action']['undefer'] = array(
				'#type' => 'submit',
				'#value' => t('Undo'),
				'#name' => 'smb_undefer_' . $payment_nid,
				'#smb_payment_nid' => $payment_nid,
				'#smb_op' => 'undefer',
				'#ajax' => $ajax,
			);
		} else {
			$form['rows'][$payment_nid]['action']['ym'] = sirius_ledger_statement_month_element();
			$form['rows'][$payment_nid]['action']['save'] = array(
				'#type' => 'submit',
				'#value' => t('Save'),
				'#name' => 'smb_save_' . $payment_nid,
				'#smb_payment_nid' => $payment_nid,
				'#smb_op' => 'save',
				'#ajax' => $ajax,
			);
			if (sirius_ledger_statement_defer_enabled()) {
				$form['rows'][$payment_nid]['action']['defer'] = array(
					'#type' => 'submit',
					'#value' => t('Defer to S2'),
					'#name' => 'smb_defer_' . $payment_nid,
					'#smb_payment_nid' => $payment_nid,
					'#smb_op' => 'defer',
					'#ajax' => $ajax,
					'#attributes' => array('title' => t('This payment must be split across more than one statement month. Take it out of the queue and allocate it in Sirius 2.')),
				);
			}
		}

		$form['rows'][$payment_nid]['close'] = array('#markup' => '</td></tr>');
	}

	$form['table_close'] = array('#markup' => '</tbody></table>');

	if ($filters['view'] != 'deferred') {
		$form['save_all'] = array(
			'#type' => 'submit',
			'#value' => ($filters['view'] == 'category' ? t('Save all categories selected on this page') : t('Save all months selected on this page')),
			'#name' => 'smb_save_all',
		);
	}

	return $form;
}

/**
 * The read-only cells for one payment.
 */

function sirius_ledger_statement_month_backfill_row($payment_node, $view = 'todo') {
	$payment_nid = $payment_node->nid;
	$account_nid = $payment_node->field_sirius_ledger_account['und'][0]['target_id'];
	$payer_nid = $payment_node->field_sirius_payer['und'][0]['target_id'];
	$payer_node = node_load($payer_nid);
	$currency = sirius_ledger_currency_from_account_nid($account_nid);
	$amt = $payment_node->field_sirius_dollar_amt['und'][0]['value'];
	$ym = sirius_ledger_statement_month_get($payment_node);

	$cells = array();

	// Payer
	$html = '';
	if ($payer_node) { $html .= '<strong>' . check_plain($payer_node->title) . '</strong>'; } else { $html .= '<em>' . t('[no payer]') . '</em>'; }
	$html .= '<div class="sirius_ledger_smb_sub">';
	$html .= check_plain(sirius_node_title($account_nid));
	$type_name = sirius_term_title($payment_node->field_sirius_payment_type['und'][0]['tid']);
	if ($type_name) { $html .= ' / ' . check_plain($type_name); }
	$html .= '<br />' . l(t('Payment #@nid', array('@nid' => $payment_nid)), "node/$payment_nid/sirius_payment_allocate", array('attributes' => array('target' => '_blank')));
	$html .= '</div>';
	$cells[] = $html;

	// Payment date
	$parts = array();
	$rcvd_ts = sirius_fieldval($payment_node, 'field_sirius_datetime_created', 'ts');
	$posted_ts = sirius_fieldval($payment_node, 'field_sirius_datetime', 'ts');
	if ($rcvd_ts > 1) { $parts[] = t('Received') . ' ' . date('m/d/Y', $rcvd_ts); }
	if ($posted_ts > 1) { $parts[] = t('Posted') . ' ' . date('m/d/Y', $posted_ts); }
	if (!$parts) { $parts[] = t('Entered') . ' ' . date('m/d/Y', $payment_node->created); }
	$cells[] = join('<br />', $parts);

	// Amount
	$cells[] = $currency->render_amt(-1 * $amt);

	// Memo. Staff have been writing the intended month here, so it gets top billing.
	$html = '';
	$notes = trim($payment_node->field_sirius_notes['und'][0]['value']);
	if (strlen($notes)) {
		$html .= '<div class="sirius_ledger_smb_memo">' . nl2br(check_plain($notes)) . '</div>';
	} else {
		$html .= '<div class="sirius_ledger_smb_memo_empty">' . t('(no memo)') . '</div>';
	}
	$parts = array();
	if ($payment_node->field_sirius_check_number['und'][0]['value']) { $parts[] = t('Check / Txn #') . ' ' . check_plain($payment_node->field_sirius_check_number['und'][0]['value']); }
	if ($payment_node->field_sirius_merchant_name['und'][0]['value']) { $parts[] = check_plain($payment_node->field_sirius_merchant_name['und'][0]['value']); }
	if ($parts) { $html .= '<div class="sirius_ledger_smb_sub">' . join(' / ', $parts) . '</div>'; }
	$cells[] = $html;

	// Allocation status
	$html = '<div id="sirius_ledger_smb_status_' . $payment_nid . '">';
	$html .= sirius_ledger_statement_month_backfill_status_render($payment_node, $view);
	$html .= '</div>';
	$html .= '<div class="sirius_ledger_smb_sub">';
	$html .= t('Payment: @status', array('@status' => $payment_node->field_sirius_payment_status['und'][0]['value']));
	$html .= '<br />' . t('A/R allocated: @allocated', array('@allocated' => $payment_node->field_sirius_ledger_allocated['und'][0]['value']));
	$html .= '</div>';
	$cells[] = $html;

	// Outstanding statement charges, by month
	$html = '<div id="sirius_ledger_smb_charges_' . $payment_nid . '">';
	$html .= sirius_ledger_statement_month_backfill_context_render($payment_node, $payer_node, $view);
	$html .= '</div>';
	$cells[] = $html;

	return $cells;
}

function sirius_ledger_statement_month_backfill_status_render($payment_node, $view = 'todo') {
	if ($view == 'category') {
		if (sirius_ledger_payment_category_get($payment_node)) {
			return '<span class="sirius_ledger_smb_assigned">' . t('Category assigned') . '</span>';
		}
		return '<span class="sirius_ledger_smb_unassigned">' . t('No category') . '</span>';
	}
	if (sirius_ledger_statement_month_get($payment_node)) {
		return '<span class="sirius_ledger_smb_assigned">' . t('Month assigned') . '</span>';
	}
	if (sirius_ledger_statement_defer_get($payment_node)) {
		return '<span class="sirius_ledger_smb_deferred">' . t('Deferred to S2') . '</span>';
	}
	return '<span class="sirius_ledger_smb_unassigned">' . t('No statement month') . '</span>';
}

/**
 * Which months might this payment be paying? The calendar months before the payment was posted (or
 * received, if it has no posted date), nearest first; how many is the look-back setting. Returns a
 * list of "Y-m", empty if the payment has no date.
 */

function sirius_ledger_statement_month_backfill_candidate_yms($payment_node, $include_own_month = FALSE) {
	return sirius_ledger_statement_month_match_candidates(sirius_ledger_statement_month_backfill_payment_ts($payment_node), $include_own_month);
}

/**
 * The date that a payment is matched on: posted, or received if it has no posted date.
 */

function sirius_ledger_statement_month_backfill_payment_ts($payment_node) {
	$ts = sirius_fieldval($payment_node, 'field_sirius_datetime', 'ts');
	if (!($ts > 1)) { $ts = sirius_fieldval($payment_node, 'field_sirius_datetime_created', 'ts'); }
	return ($ts > 1 ? $ts : NULL);
}

/**
 * How close is the payment to what was charged for the prior month?
 *
 * @return array|NULL
 *   NULL if not close. Otherwise 'tier', 'class' and 'label' for the highlight:
 *   exact => green, within a dollar amount => yellow, within a percentage of the payment => red.
 *   Checked in that order, so yellow always wins over red. The tolerances are settings; see
 *   sirius_ledger_statement_month_match_tolerances().
 */

function sirius_ledger_statement_month_backfill_match($payment_amt, $charges) {
	// Nothing charged for the month means nothing to match against.
	if (!($payment_amt > 0) || !($charges > 0)) { return NULL; }
	$tolerances = sirius_ledger_statement_month_match_tolerances();
	$diff = round(abs($charges - $payment_amt), 2);
	if ($diff < 0.005) { return array('tier' => 'exact', 'class' => 'sirius_ledger_smb_match_exact', 'label' => t('exact match')); }
	if ($tolerances['near'] > 0 && $diff <= $tolerances['near']) {
		return array('tier' => 'near', 'class' => 'sirius_ledger_smb_match_near', 'label' => t('within $@amt', array('@amt' => sirius_ledger_statement_month_match_number_render($tolerances['near']))));
	}
	if ($tolerances['far_pct'] > 0 && $diff <= round($payment_amt * $tolerances['far_pct'] / 100, 2)) {
		return array('tier' => 'far', 'class' => 'sirius_ledger_smb_match_far', 'label' => t('within @pct%', array('@pct' => sirius_ledger_statement_month_match_number_render($tolerances['far_pct']))));
	}
	return NULL;
}

/**
 * The context column: statement charges by month, or (on the category list) charges by category.
 */

function sirius_ledger_statement_month_backfill_context_render($payment_node, $payer_node, $view = 'todo') {
	if ($view == 'category') { return sirius_ledger_statement_month_backfill_category_render($payment_node, $payer_node); }
	return sirius_ledger_statement_month_backfill_charges_render($payment_node, $payer_node);
}

/**
 * The payer's charges in the account by category, so that staff can see what a payment was for.
 * Clicking a category fills in the dropdown for this payment (it does not save).
 *
 * A category is highlighted when the payment amount is close to what was charged in that category
 * for a single month: the month of the payment, or one of the look-back months before it. Same
 * colours and tolerances as the statement month match.
 */

function sirius_ledger_statement_month_backfill_category_render($payment_node, $payer_node) {
	if (!$payer_node) { return '<span class="sirius_ledger_smb_sub">' . t('n/a') . '</span>'; }

	$payment_nid = $payment_node->nid;
	$account_nid = $payment_node->field_sirius_ledger_account['und'][0]['target_id'];
	$currency = sirius_ledger_currency_from_account_nid($account_nid);
	$payment_amt = round(abs($payment_node->field_sirius_dollar_amt['und'][0]['value']), 2);

	$charges = sirius_ledger_payment_category_charges($account_nid, $payer_node->nid);
	$payer_charges = $charges[$payer_node->nid];
	$totals = sirius_ledger_payment_category_totals($payer_charges);
	if (!$totals) { return '<span class="sirius_ledger_smb_sub">' . t('No charges for this payer in this account.') . '</span>'; }

	// The months to compare against: the payment's own month, then the look-back months.
	$candidate_yms = array();
	$ts = sirius_ledger_statement_month_backfill_payment_ts($payment_node);
	if ($ts) { $candidate_yms = array_merge(array(date('Y-m', $ts)), sirius_ledger_statement_month_match_candidates($ts)); }
	$tier_ranks = array('exact' => 0, 'near' => 1, 'far' => 2);

	// Real categories first, in their usual order; "Uncategorized" last.
	$categories = array_keys(sirius_ledger_payment_category_options());
	$categories[] = SIRIUS_LEDGER_PAYMENT_CATEGORY_NONE;

	$html = '<div class="sirius_ledger_smb_charges">';
	$html .= '<table><thead><tr>';
	$html .= '<th>' . t('Category') . '</th>';
	$html .= '<th class="sirius_ledger_smb_num">' . t('Charged') . '</th>';
	$html .= '<th>' . t('Match') . '</th>';
	$html .= '</tr></thead><tbody>';
	foreach ($categories as $category) {
		if (!isset($totals[$category])) { continue; }

		// The best single-month match for this category: the closest tier, then the nearest month.
		$best = NULL;
		foreach ($candidate_yms as $delta => $ym) {
			if (!isset($payer_charges[$category][$ym])) { continue; }
			$match = sirius_ledger_statement_month_backfill_match($payment_amt, round($payer_charges[$category][$ym], 2));
			if (!$match) { continue; }
			$rank = $tier_ranks[$match['tier']] * 100 + $delta;
			if (!$best || $rank < $best['rank']) { $best = array('rank' => $rank, 'match' => $match, 'ym' => $ym); }
		}

		$label = check_plain(sirius_ledger_payment_category_render($category));
		if ($category != SIRIUS_LEDGER_PAYMENT_CATEGORY_NONE) {
			$label = '<a href="#" class="sirius_ledger_smb_pick_category" data-nid="' . $payment_nid . '" data-category="' . check_plain($category) . '" title="' . t('Use this category') . '">' . $label . '</a>';
		}

		$match_text = '';
		if ($best) {
			$match_text = date('M Y', mktime(12, 0, 0, (int) substr($best['ym'], 5, 2), 1, (int) substr($best['ym'], 0, 4))) . ': ' . $best['match']['label'];
		}

		$html .= '<tr' . ($best ? ' class="' . $best['match']['class'] . '"' : '') . '>';
		$html .= '<td>' . $label . '</td>';
		$html .= '<td class="sirius_ledger_smb_num">' . $currency->render_amt($totals[$category], array('format' => 'text')) . '</td>';
		$html .= '<td>' . $match_text . '</td>';
		$html .= '</tr>';
	}
	$html .= '</tbody></table>';
	$html .= '</div>';

	return $html;
}

/**
 * The employer's outstanding statement charges by month, so that staff can match the payment amount
 * to a statement. Clicking a month fills in the picker for this payment (it does not save).
 */

function sirius_ledger_statement_month_backfill_charges_render($payment_node, $payer_node) {
	if (!$payer_node) { return '<span class="sirius_ledger_smb_sub">' . t('n/a') . '</span>'; }

	// Payers that aren't employers (members paying their own way) work the same, with two differences:
	// hand-entered charge records count as charges, and the payment's own month is checked as well.
	$is_employer = ($payer_node->type == 'grievance_shop');

	$payment_nid = $payment_node->nid;
	$account_nid = $payment_node->field_sirius_ledger_account['und'][0]['target_id'];
	$currency = sirius_ledger_currency_from_account_nid($account_nid);
	$payment_amt = round(abs($payment_node->field_sirius_dollar_amt['und'][0]['value']), 2);

	$months = sirius_ledger_statement_month_charges($payer_node->nid, $account_nid, !$is_employer);

	// The only rows that are ever highlighted are the months just before the payment (how many is the
	// look-back setting): we compare the payment to what was CHARGED for each. It's a hint; nothing
	// is filled in or saved.
	$candidate_yms = sirius_ledger_statement_month_backfill_candidate_yms($payment_node, !$is_employer);
	$tier_ranks = array('exact' => 0, 'near' => 1, 'far' => 2);

	$rows = array();
	$best = NULL;
	$match_count = 0;
	foreach ($months as $ym => $record) {
		$match = NULL;
		$months_back = array_search($ym, $candidate_yms);
		if ($months_back !== FALSE) { $match = sirius_ledger_statement_month_backfill_match($payment_amt, $record['charges']); }

		// Months that are fully covered are left out, unless it's the highlighted month.
		if (abs($record['outstanding']) < 0.005 && !$match) { continue; }

		$link = '<a href="#" class="sirius_ledger_smb_pick" data-nid="' . $payment_nid . '" data-ym="' . $ym . '" title="' . t('Use this month') . '">';
		$link .= date('M Y', mktime(12, 0, 0, (int) substr($ym, 5, 2), 1, (int) substr($ym, 0, 4)));
		$link .= '</a>';

		// The hint above the list names the best match: the closest tier, then the nearest month.
		if ($match) {
			++$match_count;
			$rank = $tier_ranks[$match['tier']] * 100 + $months_back;
			if (!$best || $rank < $best['rank']) { $best = array('rank' => $rank, 'match' => $match, 'link' => $link); }
		}

		$row = '<tr' . ($match ? ' class="' . $match['class'] . '" title="' . $match['label'] . '"' : '') . '>';
		$row .= '<td>' . $link . '</td>';
		$row .= '<td class="sirius_ledger_smb_num">' . $currency->render_amt($record['charges'], array('format' => 'text')) . '</td>';
		$row .= '<td class="sirius_ledger_smb_num">' . $currency->render_amt($record['assigned'], array('format' => 'text')) . '</td>';
		$row .= '<td class="sirius_ledger_smb_num"><strong>' . $currency->render_amt($record['outstanding'], array('format' => 'text')) . '</strong></td>';
		$row .= '</tr>';
		$rows[] = $row;
	}

	if (!$rows) { return '<span class="sirius_ledger_smb_sub">' . t('No outstanding charges for this payer in this account.') . '</span>'; }

	$html = '';
	if ($best) {
		$html .= '<div class="sirius_ledger_smb_hint ' . $best['match']['class'] . '">';
		$html .= (count($candidate_yms) > 1 ? t('Best match:') : t('Prior month charged:'));
		$html .= ' ' . $best['link'] . ' &ndash; ' . $best['match']['label'];
		if ($match_count > 1) { $html .= ' ' . format_plural($match_count - 1, '(+1 other month)', '(+@count other months)'); }
		$html .= '</div>';
	}
	$html .= '<div class="sirius_ledger_smb_charges">';
	$html .= '<table><thead><tr>';
	$html .= '<th>' . t('Month') . '</th>';
	$html .= '<th class="sirius_ledger_smb_num">' . t('Charged') . '</th>';
	$html .= '<th class="sirius_ledger_smb_num">' . t('Assigned') . '</th>';
	$html .= '<th class="sirius_ledger_smb_num">' . t('Outstanding') . '</th>';
	$html .= '</tr></thead><tbody>';
	$html .= join('', $rows);
	$html .= '</tbody></table>';
	$html .= '</div>';

	return $html;
}

/**
 * Which payments does this submission apply to? Just the row whose "Save" was clicked, or (for
 * "Save all") every row on the page.
 */

function sirius_ledger_statement_month_backfill_form_targets($form_state) {
	$trigger = $form_state['triggering_element'];
	if ($trigger['#smb_payment_nid']) { return array($trigger['#smb_payment_nid']); }
	return $form_state['smb_payment_nids'];
}

function sirius_ledger_statement_month_backfill_form_validate($form, &$form_state) {
	$payment_nids = sirius_ledger_statement_month_backfill_form_targets($form_state);
	$is_single = (bool) $form_state['triggering_element']['#smb_payment_nid'];

	// "Defer to S2" and "Undo" don't use the month picker.
	if (in_array($form_state['triggering_element']['#smb_op'], array('defer', 'undefer'))) { return; }

	// The category list has a dropdown instead. (Drupal has already checked it against the options.)
	if ($form_state['smb_filters']['view'] == 'category') {
		foreach ($payment_nids as $payment_nid) {
			if (!isset($form['rows'][$payment_nid]['action']['category'])) { continue; }
			if ($is_single && !$form_state['values']['rows'][$payment_nid]['action']['category']) {
				form_set_error("rows][$payment_nid][action][category", t('Please select a category.'));
			}
		}
		return;
	}

	foreach ($payment_nids as $payment_nid) {
		if (!isset($form['rows'][$payment_nid]['action']['ym'])) { continue; }
		$result = sirius_ledger_statement_month_element_value($form_state['values']['rows'][$payment_nid]['action']['ym']);
		if (!$result['success']) {
			form_set_error("rows][$payment_nid][action][ym", $result['msg']);
		} else if ($is_single && !$result['ym']) {
			form_set_error("rows][$payment_nid][action][ym", t('Please select a month and a year.'));
		}
	}
}

function sirius_ledger_statement_month_backfill_form_submit($form, &$form_state) {
	$payment_nids = sirius_ledger_statement_month_backfill_form_targets($form_state);
	$is_ajax = (current_path() == 'system/ajax');

	// "Defer to S2" / "Undo" on a single row.
	$op = $form_state['triggering_element']['#smb_op'];
	if (in_array($op, array('defer', 'undefer'))) {
		$payment_nid = $form_state['triggering_element']['#smb_payment_nid'];
		$result = sirius_ledger_statement_defer_save($payment_nid, ($op == 'defer'));
		if ($is_ajax) {
			if (!$result['success']) { drupal_set_message($result['msg'], 'error'); }
			$form_state['rebuild'] = TRUE;
		} else {
			drupal_set_message($result['msg'], ($result['success'] ? 'status' : 'error'));
		}
		return;
	}

	// The category list: one row's "Save", or "Save all".
	if ($form_state['smb_filters']['view'] == 'category') {
		$count = 0;
		foreach ($payment_nids as $payment_nid) {
			if (!isset($form['rows'][$payment_nid]['action']['category'])) { continue; }
			$category = $form_state['values']['rows'][$payment_nid]['action']['category'];
			if (!$category) { continue; }

			// Never overwrite: somebody else may have categorized it since this page was loaded.
			$payment_node = node_load($payment_nid);
			if (!$payment_node || $payment_node->type != 'sirius_payment') { continue; }
			if (sirius_ledger_payment_category_get($payment_node)) {
				if (!$is_ajax) { drupal_set_message(t('Payment #@nid already has a category; it was not changed.', array('@nid' => $payment_nid)), 'warning'); }
				continue;
			}

			$result = sirius_ledger_payment_category_save($payment_nid, $category);
			if ($result['success']) {
				++$count;
			} else {
				drupal_set_message(t('Payment #@nid: @msg', array('@nid' => $payment_nid, '@msg' => $result['msg'])), 'error');
			}
		}

		if ($is_ajax) {
			$form_state['rebuild'] = TRUE;
		} else {
			drupal_set_message(format_plural($count, 'Assigned a category to 1 payment.', 'Assigned a category to @count payments.'));
		}
		return;
	}

	$count = 0;
	foreach ($payment_nids as $payment_nid) {
		if (!isset($form['rows'][$payment_nid]['action']['ym'])) { continue; }
		$result = sirius_ledger_statement_month_element_value($form_state['values']['rows'][$payment_nid]['action']['ym']);
		if (!$result['success'] || !$result['ym']) { continue; }

		// Never overwrite: this queue only fills in payments that have no statement month. (Somebody
		// else may have assigned one since this page was loaded.)
		$payment_node = node_load($payment_nid);
		if (!$payment_node || $payment_node->type != 'sirius_payment') { continue; }
		if (sirius_ledger_statement_month_get($payment_node)) {
			if (!$is_ajax) { drupal_set_message(t('Payment #@nid already has a statement month; it was not changed.', array('@nid' => $payment_nid)), 'warning'); }
			continue;
		}

		$result = sirius_ledger_statement_month_save($payment_nid, $result['ym']);
		if ($result['success']) {
			++$count;
		} else {
			drupal_set_message(t('Payment #@nid: @msg', array('@nid' => $payment_nid, '@msg' => $result['msg'])), 'error');
		}
	}

	if ($is_ajax) {
		// Rebuild so that the callback can re-render the row in its "assigned" state.
		$form_state['rebuild'] = TRUE;
	} else {
		drupal_set_message(format_plural($count, 'Assigned a statement month to 1 payment.', 'Assigned a statement month to @count payments.'));
	}
}

/**
 * Inline save: swap this row's picker for its new state, and refresh the progress indicator and the
 * outstanding charges for the other payments from the same employer on the page.
 */

function sirius_ledger_statement_month_backfill_form_ajax($form, &$form_state) {
	$payment_nid = $form_state['triggering_element']['#smb_payment_nid'];
	$selector = '#sirius_ledger_smb_action_' . $payment_nid;
	$view = $form_state['smb_filters']['view'];
	$commands = array();

	if (form_get_errors()) {
		$commands[] = ajax_command_remove("$selector .messages");
		$commands[] = ajax_command_prepend($selector, theme('status_messages'));
		return array('#type' => 'ajax', '#commands' => $commands);
	}

	$commands[] = ajax_command_replace($selector, drupal_render($form['rows'][$payment_nid]['action']) . theme('status_messages'));

	$payment_node = node_load($payment_nid);
	if ($payment_node) {
		$commands[] = ajax_command_html(
			'#sirius_ledger_smb_status_' . $payment_nid,
			sirius_ledger_statement_month_backfill_status_render($payment_node, $view)
		);
	}
	$is_saved = FALSE;
	if ($payment_node) {
		$is_saved = ($view == 'category' ? (bool) sirius_ledger_payment_category_get($payment_node) : (bool) sirius_ledger_statement_month_get($payment_node));
	}
	if ($is_saved) {

		// The same employer's other payments on this page now have one less outstanding month.
		$payer_nid = $payment_node->field_sirius_payer['und'][0]['target_id'];
		$account_nid = $payment_node->field_sirius_ledger_account['und'][0]['target_id'];
		$payer_node = node_load($payer_nid);
		foreach ($form_state['smb_payment_nids'] as $other_nid) {
			$other_node = node_load($other_nid);
			if (!$other_node) { continue; }
			if ($other_node->field_sirius_payer['und'][0]['target_id'] != $payer_nid) { continue; }
			if ($other_node->field_sirius_ledger_account['und'][0]['target_id'] != $account_nid) { continue; }
			$commands[] = ajax_command_html(
				'#sirius_ledger_smb_charges_' . $other_nid,
				sirius_ledger_statement_month_backfill_context_render($other_node, $payer_node, $view)
			);
		}
	}

	$commands[] = ajax_command_replace('#sirius_ledger_smb_progress', sirius_ledger_statement_month_backfill_progress_render($form_state['smb_filters']));

	return array('#type' => 'ajax', '#commands' => $commands);
}
