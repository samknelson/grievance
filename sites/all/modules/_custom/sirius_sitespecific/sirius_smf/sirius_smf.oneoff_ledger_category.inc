<?php

// Category auto-assign for the account that takes a category (Health Fund - Employee Contributions).
// See sirius_ledger.payment_category.inc.
//
// Assigns a category wherever the data alone settles it, so that staff only work the queue for the
// records that need a person. The rules, always in this order (later rules depend on earlier ones):
//
//   1.  Plugin entries, by plugin type: stamp ledger_json.category on the A/R entry.
//   2.  Charge records, by payment type: set the category on the payment record.
//   2b. Charge records of the types in $memo_charge_types, by a keyword in the memo.
//   2c. Charge records of the types in $amount_charge_types that 2b left, by their amount.
//   3.  Payments and credits: if every charge of every person the record is posted to is in one and
//       the same category, set that category on the payment record.
//   4.  Payments of the types in $memo_payment_types that rule 3 skipped, by a keyword in the memo.
//   5.  Payments and credits that are still left, by their amount.
//
// The amount rules: an amount points to a category when enough known records have exactly that amount
// and every one of them is in that one category. The amounts are worked out from the data on each run
// (and printed), plus the hours purchase price list. Exact amounts only.
//
// The memo rules only fill in: they never override rule 2 or rule 3. A memo that has keywords for two
// different categories is skipped, not guessed. Memo text is read but never printed or logged.
//
// It never overwrites a category that is already set, never changes an amount,
// date, memo, key, allocation or balance, and never touches another account. It is safe to run any
// number of times; a second run with no new data changes nothing.
//
// Test (reports what it would do, writes nothing):
// drush --user=1 php-eval "sirius_require('sirius_smf', 'sirius_smf.oneoff_ledger_category.inc'); sirius_smf_oneoff_ledger_category('test');"
//
// Live:
// drush --user=1 php-eval "sirius_require('sirius_smf', 'sirius_smf.oneoff_ledger_category.inc'); sirius_smf_oneoff_ledger_category('live');"
//
// Drush and the web session can resolve different domains. The script prints the one it is using; to
// force one, pass its node ID as the second argument: sirius_smf_oneoff_ledger_category('test', 2457501);

function sirius_smf_oneoff_ledger_category($mode = 'test', $domain_nid = NULL) {
	// Rule 1: plugin type => category.
	$plugin_map = array(
		'monthly_benefit' => 'ee_contribution',
		'smf-echp' => 'ee_hours_purchase',
	);

	// Rule 2: payment type name => category. ("Adjustment - Charge" is deliberately not here: those
	// records are a mix, and are categorized by hand in the queue.)
	$payment_type_map = array(
		'COBRA Charge' => 'cobra',
	);

	// Rules 2b and 4: a whole word in the memo (any case) => category. Agreed with the fund 2026-11.
	$memo_keywords = array(
		'cobra' => 'cobra',
		'kaiser' => 'ee_contribution',
		'dp' => 'domestic_partnership',
		'domestic' => 'domestic_partnership',
	);
	// Keywords that only count when no other category's keyword is in the memo. "Kaiser" is the
	// carrier, not the kind of charge: "DP Charge for Kaiser October Coverage" is Domestic Partnership.
	$memo_weak_keywords = array('kaiser');
	// Rule 2b applies to these charge types, rule 4 to these payment types. Other types are never
	// categorized from the memo.
	$memo_charge_types = array('Adjustment - Charge');
	$memo_payment_types = array('Stripe', 'Offline Payment');

	// Rules 2c and 5: an amount points to a category when at least this many known records have
	// exactly that amount, and all of them are in that one category.
	$amount_min_records = 5;
	// EE Contribution is only ever assigned from the amount for a single month's rate: $25 and $50,
	// and $20, which is an old rate. Per the fund (2026-11): multiples such as $100, $150 and $200 are
	// NOT treated as several months of contributions. Those are categorized by hand.
	$amount_ee_contribution = array('20.00', '25.00', '50.00');
	// Rule 2c applies to these charge types. Rule 5 applies to every payment and credit type.
	$amount_charge_types = array('Adjustment - Charge');

	if ($mode != 'live') { $mode = 'test'; }
	$is_live = ($mode == 'live');

	//
	// Resolve everything before doing anything.
	//

	if ($domain_nid) { sirius_domain($domain_nid); }
	$domain_nid = sirius_domain_nid();
	print "Mode: $mode\n";
	print "Domain: " . ($domain_nid ? sirius_node_title($domain_nid) . " ($domain_nid)" : '[none]') . "\n";

	if (!sirius_ledger_payment_category_enabled()) {
		print "The category field has not been created yet. Revert the grievance_content_types feature first. Nothing done.\n";
		return;
	}
	$options = sirius_ledger_payment_category_options();
	foreach (array_merge(array_values($plugin_map), array_values($payment_type_map), array_values($memo_keywords)) as $category) {
		if (!isset($options[$category])) {
			print "Unknown category [$category]. Nothing done.\n";
			return;
		}
	}

	$account_nid = sirius_ledger_payment_category_account_nid();
	$account_node = ($account_nid ? node_load($account_nid) : NULL);
	if (!$account_node || $account_node->type != 'sirius_ledger_account') {
		print "No account found for this domain. Set \"Account that needs a category\" at sirius/ledger/statement-month/config, or pass the domain's node ID as the second argument. Nothing done.\n";
		return;
	}
	print "Account: " . $account_node->title . " ($account_nid)\n\n";

	$stats = array();

	//
	// Rule 1: plugin entries, by plugin type. Charges and credits alike.
	//

	print "Rule 1: plugin entries\n";
	$where = "where ledger_account = :account_nid ";
	$where .= "and json_valid(ledger_json) ";
	$where .= "and json_unquote(json_extract(ledger_json, '$.plugin.type_id')) = :plugin_type ";

	foreach ($plugin_map as $plugin_type => $category) {
		$sql_args = array(':account_nid' => $account_nid, ':plugin_type' => $plugin_type);

		$hr = db_query("select count(*) as c from sirius_ledger_ar $where and json_extract(ledger_json, '$.category') is not null", $sql_args)->fetchAssoc();
		$already = (int) $hr['c'];
		$hr = db_query("select count(*) as c from sirius_ledger_ar $where and json_extract(ledger_json, '$.category') is null", $sql_args)->fetchAssoc();
		$todo = (int) $hr['c'];

		$assigned = 0;
		if ($is_live && $todo) {
			// Adds the one key; the rest of the JSON, and every other column, is left as it was.
			$sql = "update sirius_ledger_ar set ledger_json = json_set(ledger_json, '$.category', :category) $where and json_extract(ledger_json, '$.category') is null";
			$assigned = (int) db_query($sql, $sql_args + array(':category' => $category), array('return' => Database::RETURN_AFFECTED));
		}

		$stats['rule1'][$plugin_type] = array('category' => $category, 'to_assign' => $todo, 'assigned' => $assigned, 'already_set' => $already);
		print "  [$plugin_type] => [$category]: " . ($is_live ? "$assigned assigned" : "$todo to assign") . ", $already already set (left alone)\n";
	}

	// Plugin types that there is no rule for.
	$sql = "select json_unquote(json_extract(ledger_json, '$.plugin.type_id')) as plugin_type, count(*) as c ";
	$sql .= "from sirius_ledger_ar ";
	$sql .= "where ledger_account = :account_nid ";
	$sql .= "and json_valid(ledger_json) ";
	$sql .= "and json_extract(ledger_json, '$.plugin.type_id') is not null ";
	$sql .= "and json_extract(ledger_json, '$.category') is null ";
	$sql .= "group by plugin_type ";
	$stmt = db_query($sql, array(':account_nid' => $account_nid));
	while ($hr = $stmt->fetchAssoc()) {
		if (isset($plugin_map[$hr['plugin_type']])) { continue; }
		$stats['rule1_unknown_plugin'][$hr['plugin_type']] = (int) $hr['c'];
		print "  No rule for plugin type [" . $hr['plugin_type'] . "]: " . $hr['c'] . " entries skipped\n";
	}

	//
	// Rule 2: charge records, by payment type.
	//

	print "\nRule 2: charge records\n";
	foreach ($payment_type_map as $type_name => $category) {
		$sql = "select node.nid, cat.entity_id as has_category ";
		$sql .= "from node ";
		$sql .= "join field_data_field_sirius_ledger_account account on account.entity_type = 'node' and account.entity_id = node.nid ";
		$sql .= "join field_data_field_sirius_payment_type ptype on ptype.entity_type = 'node' and ptype.entity_id = node.nid ";
		$sql .= "join taxonomy_term_data term on term.tid = ptype.field_sirius_payment_type_tid ";
		$sql .= "left join field_data_field_sirius_payment_category cat on cat.entity_type = 'node' and cat.entity_id = node.nid and cat.deleted = 0 ";
		$sql .= "where node.type = 'sirius_payment' ";
		$sql .= "and account.field_sirius_ledger_account_target_id = :account_nid ";
		$sql .= "and term.name = :type_name ";
		$sql .= "order by node.nid ";
		$stmt = db_query($sql, array(':account_nid' => $account_nid, ':type_name' => $type_name));

		$todo = $already = $assigned = $failed = 0;
		$payment_nids = array();
		while ($hr = $stmt->fetchAssoc()) {
			if ($hr['has_category']) { ++$already; continue; }
			$payment_nids[$hr['nid']] = $hr['nid'];
		}
		$todo = count($payment_nids);

		if ($is_live) {
			foreach ($payment_nids as $payment_nid) {
				$result = sirius_ledger_payment_category_save($payment_nid, $category, 'auto-assign script, rule 2');
				if ($result['success']) { ++$assigned; } else { ++$failed; }
			}
		}

		$stats['rule2'][$type_name] = array('category' => $category, 'to_assign' => $todo, 'assigned' => $assigned, 'failed' => $failed, 'already_set' => $already);
		print "  [$type_name] => [$category]: " . ($is_live ? "$assigned assigned" : "$todo to assign") . ", $already already set (left alone)" . ($failed ? ", $failed FAILED" : '') . "\n";
	}

	//
	// Rule 2b: charge records, by a keyword in the memo.
	//

	print "\nRule 2b: charge records, by memo keyword\n";
	$sql = "select node.nid, term.name as type_name, notes.field_sirius_notes_value as memo ";
	$sql .= "from node ";
	$sql .= "join field_data_field_sirius_ledger_account account on account.entity_type = 'node' and account.entity_id = node.nid ";
	$sql .= "join field_data_field_sirius_payment_type ptype on ptype.entity_type = 'node' and ptype.entity_id = node.nid ";
	$sql .= "join taxonomy_term_data term on term.tid = ptype.field_sirius_payment_type_tid ";
	$sql .= "left join field_data_field_sirius_notes notes on notes.entity_type = 'node' and notes.entity_id = node.nid ";
	$sql .= "left join field_data_field_sirius_payment_category cat on cat.entity_type = 'node' and cat.entity_id = node.nid and cat.deleted = 0 ";
	$sql .= "where node.type = 'sirius_payment' ";
	$sql .= "and account.field_sirius_ledger_account_target_id = :account_nid ";
	$sql .= "and term.name in (:type_names) ";
	$sql .= "and cat.entity_id is null ";
	$sql .= "order by node.nid ";
	$stmt = db_query($sql, array(':account_nid' => $account_nid, ':type_names' => $memo_charge_types));

	// Payment nid => category, for rule 3 (which in test mode can't read it back from the record).
	$memo_charge_categories = array();
	$rule2b = array('records' => 0, 'assigned' => array(), 'conflict' => 0, 'no_keyword' => 0, 'failed' => 0);
	while ($hr = $stmt->fetchAssoc()) {
		++$rule2b['records'];
		$memo_match = sirius_smf_oneoff_ledger_category_memo($hr['memo'], $memo_keywords, $memo_weak_keywords);
		if (!$memo_match) { ++$rule2b['no_keyword']; continue; }
		if ($memo_match['conflict']) { ++$rule2b['conflict']; continue; }

		if ($is_live) {
			$result = sirius_ledger_payment_category_save($hr['nid'], $memo_match['category'], 'auto-assign script, rule 2b, memo keyword "' . $memo_match['keyword'] . '"');
			if (!$result['success']) { ++$rule2b['failed']; continue; }
		}
		$memo_charge_categories[$hr['nid']] = $memo_match['category'];
		$key = $memo_match['keyword'] . ' => ' . $memo_match['category'];
		if (!isset($rule2b['assigned'][$key])) { $rule2b['assigned'][$key] = 0; }
		++$rule2b['assigned'][$key];
	}
	$stats['rule2b'] = $rule2b;
	print "  Records with no category (" . join(', ', $memo_charge_types) . "): " . $rule2b['records'] . "\n";
	foreach ($rule2b['assigned'] as $key => $count) { print "  [$key]: $count " . ($is_live ? 'assigned' : 'to assign') . "\n"; }
	print "  Skipped, memo has keywords for more than one category: " . $rule2b['conflict'] . "\n";
	print "  Skipped, no keyword in the memo: " . $rule2b['no_keyword'] . "\n";
	if ($rule2b['failed']) { print "  SAVE FAILED: " . $rule2b['failed'] . "\n"; }

	//
	// The amounts that point to one category, for rules 2c and 5. Worked out here, from what is known
	// before rule 3 runs: plugin entries, and payment records that have a category (or would get one
	// from rules 2 and 2b).
	//

	print "\nAmounts that point to one category (at least $amount_min_records known records, all in one category)\n";
	$amount_evidence = array();

	$sql = "select round(abs(ledger_amount), 2) as amount, ";
	$sql .= "json_unquote(json_extract(ledger_json, '$.category')) as stamp, ";
	$sql .= "json_unquote(json_extract(ledger_json, '$.plugin.type_id')) as plugin_type, ";
	$sql .= "count(*) as c ";
	$sql .= "from sirius_ledger_ar ";
	$sql .= "where ledger_account = :account_nid ";
	$sql .= "and json_valid(ledger_json) ";
	$sql .= "and json_extract(ledger_json, '$.plugin.type_id') is not null ";
	$sql .= "and abs(ledger_amount) > 0 ";
	$sql .= "group by amount, stamp, plugin_type ";
	$stmt = db_query($sql, array(':account_nid' => $account_nid));
	while ($hr = $stmt->fetchAssoc()) {
		$category = $hr['stamp'];
		if (!$category && isset($plugin_map[$hr['plugin_type']])) { $category = $plugin_map[$hr['plugin_type']]; }
		if (!$category || !isset($options[$category])) { continue; }
		$amount_key = number_format((float) $hr['amount'], 2, '.', '');
		if (!isset($amount_evidence[$amount_key][$category])) { $amount_evidence[$amount_key][$category] = 0; }
		$amount_evidence[$amount_key][$category] += $hr['c'];
	}

	$sql = "select node.nid, round(abs(amt.field_sirius_dollar_amt_value), 2) as amount, ";
	$sql .= "cat.field_sirius_payment_category_value as payment_category, term.name as type_name ";
	$sql .= "from node ";
	$sql .= "join field_data_field_sirius_ledger_account account on account.entity_type = 'node' and account.entity_id = node.nid ";
	$sql .= "join field_data_field_sirius_dollar_amt amt on amt.entity_type = 'node' and amt.entity_id = node.nid ";
	$sql .= "left join field_data_field_sirius_payment_status status on status.entity_type = 'node' and status.entity_id = node.nid ";
	$sql .= "left join field_data_field_sirius_payment_type ptype on ptype.entity_type = 'node' and ptype.entity_id = node.nid ";
	$sql .= "left join taxonomy_term_data term on term.tid = ptype.field_sirius_payment_type_tid ";
	$sql .= "left join field_data_field_sirius_payment_category cat on cat.entity_type = 'node' and cat.entity_id = node.nid and cat.deleted = 0 ";
	$sql .= "where node.type = 'sirius_payment' ";
	$sql .= "and account.field_sirius_ledger_account_target_id = :account_nid ";
	$sql .= "and abs(amt.field_sirius_dollar_amt_value) > 0 ";
	$sql .= "and (status.field_sirius_payment_status_value is null or status.field_sirius_payment_status_value not in ('Canceled', 'Failed')) ";
	$stmt = db_query($sql, array(':account_nid' => $account_nid));
	while ($hr = $stmt->fetchAssoc()) {
		$category = $hr['payment_category'];
		if (!$category && isset($payment_type_map[$hr['type_name']])) { $category = $payment_type_map[$hr['type_name']]; }
		if (!$category && isset($memo_charge_categories[$hr['nid']])) { $category = $memo_charge_categories[$hr['nid']]; }
		if (!$category || !isset($options[$category])) { continue; }
		$amount_key = number_format((float) $hr['amount'], 2, '.', '');
		if (!isset($amount_evidence[$amount_key][$category])) { $amount_evidence[$amount_key][$category] = 0; }
		++$amount_evidence[$amount_key][$category];
	}

	// Amount ("50.00") => category, how many known records, and where the rule came from.
	$amount_map = array();
	foreach ($amount_evidence as $amount_key => $by_category) {
		if (count($by_category) != 1) { continue; }
		$category = key($by_category);
		if ($by_category[$category] < $amount_min_records) { continue; }
		if ($category == 'ee_contribution' && !in_array($amount_key, $amount_ee_contribution)) { continue; }
		$amount_map[$amount_key] = array('category' => $category, 'known' => $by_category[$category], 'source' => 'known records');
	}

	// The hours purchase price list is fixed, so those amounts count even with few known records, as
	// long as no known record at that amount is in a different category.
	if (isset($options['ee_hours_purchase'])) {
		sirius_require('sirius_smf', 'sirius_smf.echp.inc');
		$echp = Sirius_Smf_Echp::getInstance();
		for ($hrs = 0; $hrs < 100; ++$hrs) {
			$price = $echp->price($hrs);
			if (!($price > 0)) { continue; }
			$amount_key = number_format((float) $price, 2, '.', '');
			if (isset($amount_map[$amount_key])) { continue; }
			$by_category = (isset($amount_evidence[$amount_key]) ? $amount_evidence[$amount_key] : array());
			$known = (isset($by_category['ee_hours_purchase']) ? $by_category['ee_hours_purchase'] : 0);
			unset($by_category['ee_hours_purchase']);
			if ($by_category) { continue; }
			$amount_map[$amount_key] = array('category' => 'ee_hours_purchase', 'known' => $known, 'source' => 'hours purchase price list');
		}
	}

	uksort($amount_map, function($a, $b) { return (float) $a <=> (float) $b; });
	foreach ($amount_map as $amount_key => $amount_rule) {
		print "  \$$amount_key => [" . $amount_rule['category'] . "] (" . $amount_rule['known'] . " known; " . $amount_rule['source'] . ")\n";
	}
	if (!$amount_map) { print "  (none)\n"; }
	$stats['amount_map'] = $amount_map;

	//
	// Rule 2c: charge records that rule 2b left, by amount.
	//

	print "\nRule 2c: charge records, by amount\n";
	$sql = "select node.nid, round(abs(amt.field_sirius_dollar_amt_value), 2) as amount ";
	$sql .= "from node ";
	$sql .= "join field_data_field_sirius_ledger_account account on account.entity_type = 'node' and account.entity_id = node.nid ";
	$sql .= "join field_data_field_sirius_dollar_amt amt on amt.entity_type = 'node' and amt.entity_id = node.nid ";
	$sql .= "join field_data_field_sirius_payment_type ptype on ptype.entity_type = 'node' and ptype.entity_id = node.nid ";
	$sql .= "join taxonomy_term_data term on term.tid = ptype.field_sirius_payment_type_tid ";
	$sql .= "left join field_data_field_sirius_payment_category cat on cat.entity_type = 'node' and cat.entity_id = node.nid and cat.deleted = 0 ";
	$sql .= "where node.type = 'sirius_payment' ";
	$sql .= "and account.field_sirius_ledger_account_target_id = :account_nid ";
	$sql .= "and term.name in (:type_names) ";
	$sql .= "and cat.entity_id is null ";
	$sql .= "order by node.nid ";
	$stmt = db_query($sql, array(':account_nid' => $account_nid, ':type_names' => $amount_charge_types));

	$rule2c = array('records' => 0, 'assigned' => array(), 'no_amount_rule' => 0, 'failed' => 0);
	while ($hr = $stmt->fetchAssoc()) {
		// Already settled by rule 2b in this run (in test mode nothing was written, so it is still listed).
		if (isset($memo_charge_categories[$hr['nid']])) { continue; }
		++$rule2c['records'];
		$amount_key = number_format((float) $hr['amount'], 2, '.', '');
		if (!isset($amount_map[$amount_key])) { ++$rule2c['no_amount_rule']; continue; }
		$category = $amount_map[$amount_key]['category'];

		if ($is_live) {
			$result = sirius_ledger_payment_category_save($hr['nid'], $category, 'auto-assign script, rule 2c, amount $' . $amount_key);
			if (!$result['success']) { ++$rule2c['failed']; continue; }
		}
		// Rule 3 reads charge categories that were worked out in this run from this list.
		$memo_charge_categories[$hr['nid']] = $category;
		$key = '$' . $amount_key . ' => ' . $category;
		if (!isset($rule2c['assigned'][$key])) { $rule2c['assigned'][$key] = 0; }
		++$rule2c['assigned'][$key];
	}
	$stats['rule2c'] = $rule2c;
	print "  Records still with no category (" . join(', ', $amount_charge_types) . "): " . $rule2c['records'] . "\n";
	foreach ($rule2c['assigned'] as $key => $count) { print "  [$key]: $count " . ($is_live ? 'assigned' : 'to assign') . "\n"; }
	print "  Left for the queue, amount does not point to one category: " . $rule2c['no_amount_rule'] . "\n";
	if ($rule2c['failed']) { print "  SAVE FAILED: " . $rule2c['failed'] . "\n"; }

	//
	// Rule 3: payments and credits, by what the people on the record were charged.
	// Rule 4: for the ones that rule 3 skips, a keyword in the memo.
	// Rule 5: for the ones still left, the amount.
	//

	print "\nRule 3: payments and credits (then rule 4: memo keyword, then rule 5: amount, for those that rule 3 skips)\n";

	// Every person's charge categories in the account. In test mode rules 1 and 2 have written nothing,
	// so the category is worked out the way they would have left it: the entry's stamp, else the
	// plugin rule; the payment record's category, else the payment type rule, else the memo rule.
	$sql = "select ar.ledger_participant, rn.type as reference_type, ";
	$sql .= "case when rn.type = 'sirius_payment' then rn.nid end as payment_nid, ";
	$sql .= "json_unquote(json_extract(ar.ledger_json, '$.category')) as stamp, ";
	$sql .= "json_unquote(json_extract(ar.ledger_json, '$.plugin.type_id')) as plugin_type, ";
	$sql .= "pc.field_sirius_payment_category_value as payment_category, ";
	$sql .= "term.name as type_name, ";
	$sql .= "count(*) as c ";
	$sql .= "from sirius_ledger_ar ar ";
	$sql .= "left join node rn on rn.nid = ar.ledger_reference ";
	$sql .= "left join field_data_field_sirius_payment_category pc on pc.entity_type = 'node' and pc.entity_id = rn.nid and pc.deleted = 0 ";
	$sql .= "left join field_data_field_sirius_payment_type ptype on ptype.entity_type = 'node' and ptype.entity_id = rn.nid ";
	$sql .= "left join taxonomy_term_data term on term.tid = ptype.field_sirius_payment_type_tid ";
	$sql .= "where ar.ledger_account = :account_nid ";
	// Charges only: plugin entries, and positive entries on payment records.
	$sql .= "and (rn.nid is null or rn.type != 'sirius_payment' or ar.ledger_amount > 0) ";
	$sql .= "group by ar.ledger_participant, reference_type, payment_nid, stamp, plugin_type, payment_category, type_name ";
	$stmt = db_query($sql, array(':account_nid' => $account_nid));

	$person_categories = array();
	while ($hr = $stmt->fetchAssoc()) {
		if ($hr['reference_type'] == 'sirius_payment') {
			$category = $hr['payment_category'];
			if (!$category && isset($payment_type_map[$hr['type_name']])) { $category = $payment_type_map[$hr['type_name']]; }
			if (!$category && isset($memo_charge_categories[$hr['payment_nid']])) { $category = $memo_charge_categories[$hr['payment_nid']]; }
		} else {
			$category = $hr['stamp'];
			if (!$category && isset($plugin_map[$hr['plugin_type']])) { $category = $plugin_map[$hr['plugin_type']]; }
		}
		if (!$category || !isset($options[$category])) { $category = SIRIUS_LEDGER_PAYMENT_CATEGORY_NONE; }
		$person_categories[$hr['ledger_participant']][$category] = TRUE;
	}

	// Payment and credit records (stored negative) in the account with no category, and who each is
	// posted to. A record with no entries yet falls back to its payer.
	$sql = "select node.nid, ";
	$sql .= "payer.field_sirius_payer_target_id as payer_nid, ";
	$sql .= "status.field_sirius_payment_status_value as payment_status, ";
	$sql .= "term.name as type_name, ";
	$sql .= "notes.field_sirius_notes_value as memo, ";
	$sql .= "round(abs(amt.field_sirius_dollar_amt_value), 2) as amount, ";
	$sql .= "ar.ledger_participant ";
	$sql .= "from node ";
	$sql .= "join field_data_field_sirius_ledger_account account on account.entity_type = 'node' and account.entity_id = node.nid ";
	$sql .= "join field_data_field_sirius_dollar_amt amt on amt.entity_type = 'node' and amt.entity_id = node.nid ";
	$sql .= "left join field_data_field_sirius_payer payer on payer.entity_type = 'node' and payer.entity_id = node.nid ";
	$sql .= "left join field_data_field_sirius_payment_status status on status.entity_type = 'node' and status.entity_id = node.nid ";
	$sql .= "left join field_data_field_sirius_payment_type ptype on ptype.entity_type = 'node' and ptype.entity_id = node.nid ";
	$sql .= "left join taxonomy_term_data term on term.tid = ptype.field_sirius_payment_type_tid ";
	$sql .= "left join field_data_field_sirius_notes notes on notes.entity_type = 'node' and notes.entity_id = node.nid ";
	$sql .= "left join field_data_field_sirius_payment_category cat on cat.entity_type = 'node' and cat.entity_id = node.nid and cat.deleted = 0 ";
	$sql .= "left join sirius_ledger_ar ar on ar.ledger_reference = node.nid and ar.ledger_account = account.field_sirius_ledger_account_target_id ";
	$sql .= "where node.type = 'sirius_payment' ";
	$sql .= "and account.field_sirius_ledger_account_target_id = :account_nid ";
	$sql .= "and amt.field_sirius_dollar_amt_value < 0 ";
	$sql .= "and cat.entity_id is null ";
	$sql .= "order by node.nid ";
	$stmt = db_query($sql, array(':account_nid' => $account_nid));

	$records = array();
	while ($hr = $stmt->fetchAssoc()) {
		$payment_nid = $hr['nid'];
		if (!isset($records[$payment_nid])) {
			$records[$payment_nid] = array('status' => $hr['payment_status'], 'type_name' => $hr['type_name'], 'payer_nid' => $hr['payer_nid'], 'memo' => $hr['memo'], 'amount' => $hr['amount'], 'people' => array());
		}
		if ($hr['ledger_participant']) { $records[$payment_nid]['people'][$hr['ledger_participant']] = TRUE; }
	}

	$skip_labels = array(
		'closed' => 'payment is canceled or failed',
		'nobody' => 'record has no entries and no payer',
		'no_charges' => 'nobody on the record has any charges',
		'uncategorized' => 'someone on the record has a charge with no category yet',
		'mixed' => 'the people on the record have charges in more than one category',
		'failed' => 'SAVE FAILED',
	);
	$rule3 = array('assigned' => array(), 'skipped' => array(), 'by_type' => array());
	$rule4 = array('assigned' => array(), 'conflict' => 0);
	$rule5 = array('assigned' => array());

	foreach ($records as $payment_nid => $record) {
		$type_name = ($record['type_name'] ? $record['type_name'] : '[no payment type]');
		if (!isset($rule3['by_type'][$type_name])) { $rule3['by_type'][$type_name] = array('records' => 0, 'assigned' => 0); }
		++$rule3['by_type'][$type_name]['records'];

		$skip = NULL;
		$category = NULL;

		$people = array_keys($record['people']);
		if (!$people && $record['payer_nid']) { $people = array($record['payer_nid']); }

		if (in_array($record['status'], array('Canceled', 'Failed'))) {
			$skip = 'closed';
		} else if (!$people) {
			$skip = 'nobody';
		} else {
			$categories = array();
			foreach ($people as $person_nid) {
				if (isset($person_categories[$person_nid])) { $categories += $person_categories[$person_nid]; }
			}
			if (!$categories) {
				$skip = 'no_charges';
			} else if (isset($categories[SIRIUS_LEDGER_PAYMENT_CATEGORY_NONE])) {
				$skip = 'uncategorized';
			} else if (count($categories) > 1) {
				$skip = 'mixed';
			} else {
				$category = key($categories);
			}
		}

		$source = 'auto-assign script, rule 3';

		// Rule 4: rule 3 couldn't settle it (anything but canceled / failed). Try the memo.
		$by_memo = FALSE;
		if ($skip && $skip != 'closed' && in_array($record['type_name'], $memo_payment_types)) {
			$memo_match = sirius_smf_oneoff_ledger_category_memo($record['memo'], $memo_keywords, $memo_weak_keywords);
			if ($memo_match && $memo_match['conflict']) {
				++$rule4['conflict'];
			} else if ($memo_match) {
				$skip = NULL;
				$by_memo = TRUE;
				$category = $memo_match['category'];
				$source = 'auto-assign script, rule 4, memo keyword "' . $memo_match['keyword'] . '"';
				$memo_key = $memo_match['keyword'] . ' => ' . $memo_match['category'];
			}
		}

		// Rule 5: still not settled. Try the amount.
		$by_amount = FALSE;
		if ($skip && $skip != 'closed') {
			$amount_key = number_format((float) $record['amount'], 2, '.', '');
			if (isset($amount_map[$amount_key])) {
				$skip = NULL;
				$by_amount = TRUE;
				$category = $amount_map[$amount_key]['category'];
				$source = 'auto-assign script, rule 5, amount $' . $amount_key;
				$amount_stat_key = '$' . $amount_key . ' => ' . $category;
			}
		}

		if (!$skip && $is_live) {
			$result = sirius_ledger_payment_category_save($payment_nid, $category, $source);
			if (!$result['success']) { $skip = 'failed'; }
		}

		if ($skip) {
			if (!isset($rule3['skipped'][$skip])) { $rule3['skipped'][$skip] = 0; }
			++$rule3['skipped'][$skip];
			continue;
		}

		++$rule3['by_type'][$type_name]['assigned'];
		if ($by_memo) {
			if (!isset($rule4['assigned'][$memo_key])) { $rule4['assigned'][$memo_key] = 0; }
			++$rule4['assigned'][$memo_key];
			continue;
		}
		if ($by_amount) {
			if (!isset($rule5['assigned'][$amount_stat_key])) { $rule5['assigned'][$amount_stat_key] = 0; }
			++$rule5['assigned'][$amount_stat_key];
			continue;
		}
		if (!isset($rule3['assigned'][$category])) { $rule3['assigned'][$category] = 0; }
		++$rule3['assigned'][$category];
	}
	$stats['rule3'] = $rule3;
	$stats['rule4'] = $rule4;
	$stats['rule5'] = $rule5;

	print "  Records with no category: " . count($records) . "\n";
	foreach ($rule3['assigned'] as $category => $count) {
		print "  Rule 3 => [$category]: $count " . ($is_live ? 'assigned' : 'to assign') . "\n";
	}
	foreach ($rule4['assigned'] as $key => $count) {
		print "  Rule 4 (memo, " . join(' / ', $memo_payment_types) . " only) [$key]: $count " . ($is_live ? 'assigned' : 'to assign') . "\n";
	}
	print "  Rule 4 skipped, memo has keywords for more than one category: " . $rule4['conflict'] . "\n";
	foreach ($rule5['assigned'] as $key => $count) {
		print "  Rule 5 (amount) [$key]: $count " . ($is_live ? 'assigned' : 'to assign') . "\n";
	}
	foreach ($rule3['skipped'] as $skip => $count) {
		print "  Left for the queue, " . $skip_labels[$skip] . ": $count\n";
	}
	print "  By payment type:\n";
	ksort($rule3['by_type']);
	foreach ($rule3['by_type'] as $type_name => $counts) {
		print "    [$type_name]: " . $counts['assigned'] . " of " . $counts['records'] . ($is_live ? ' assigned' : ' to assign') . "\n";
	}

	//
	// Wrap up
	//

	if ($is_live) {
		global $user;
		sirius_log(
			'ledger:category',
			'auto_assign',
			'Category auto-assign script run (live) on ' . $account_node->title,
			'Rules 3, 4 and 5 assigned ' . (array_sum($rule3['assigned']) + array_sum($rule4['assigned']) + array_sum($rule5['assigned'])) . ' of ' . count($records) . ' payment and credit records.',
			'',
			array($account_nid),
			NULL,
			array('mode' => $mode, 'uid' => $user->uid, 'ts' => time(), 'account_nid' => $account_nid, 'stats' => $stats)
		);
		print "\nDone. A log entry was written with these counts.\n";
	} else {
		print "\nTest mode: nothing was changed.\n";
	}
}

/**
 * Which category do the keywords in a memo point to?
 *
 * @return array|NULL
 *   NULL if no keyword is in the memo. array('conflict' => TRUE) if keywords for more than one
 *   category are. Otherwise 'category' and the 'keyword' that matched. Keywords match whole words,
 *   in any case. A weak keyword is ignored when another category's (non-weak) keyword is present.
 */

function sirius_smf_oneoff_ledger_category_memo($memo, $memo_keywords, $memo_weak_keywords = array()) {
	$found = array();
	$found_weak = array();
	foreach ($memo_keywords as $keyword => $category) {
		if (preg_match('/\\b' . preg_quote($keyword, '/') . '\\b/i', (string) $memo)) {
			if (in_array($keyword, $memo_weak_keywords)) {
				if (!isset($found_weak[$category])) { $found_weak[$category] = $keyword; }
			} else {
				if (!isset($found[$category])) { $found[$category] = $keyword; }
			}
		}
	}
	// Weak keywords only count when nothing stronger was found.
	if (!$found) { $found = $found_weak; }
	if (!$found) { return NULL; }
	if (count($found) > 1) { return array('conflict' => TRUE); }
	return array('category' => key($found), 'keyword' => current($found), 'conflict' => FALSE);
}
