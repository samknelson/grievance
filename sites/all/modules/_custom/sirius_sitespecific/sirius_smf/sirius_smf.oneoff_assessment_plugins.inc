<?php

// Sets up the SMF Interest and SMF LD charge plugins on each ledger policy: one of each per account,
// with the participant set to EMPLOYER. Safe to run more than once; a policy that is already set up
// is left alone. Nothing is deleted, and other plugins on the policy are not touched.
//
// Test (changes nothing, prints what it would do):
// DRUSH_PHP=/usr/bin/php8.2 drush --user=1 php-eval "sirius_require('sirius_smf', 'sirius_smf.oneoff_assessment_plugins.inc'); sirius_smf_oneoff_assessment_plugins('test');"
//
// Live:
// DRUSH_PHP=/usr/bin/php8.2 drush --user=1 php-eval "sirius_require('sirius_smf', 'sirius_smf.oneoff_assessment_plugins.inc'); sirius_smf_oneoff_assessment_plugins('live');"

function sirius_smf_oneoff_assessment_plugins($mode = 'test') {
	if ($mode != 'live') { $mode = 'test'; }

	$policy_nids = array(
		8868661,
		8868663,
		13226281,
		15935688,
		8868660,
		16973294,
		16750804,
		16973310,
		16968085,
		16973312,
		18436116,
		17253121,
		16973308,
		17421089,
	);

	// Account title => short label used in the plugin title.
	$account_titles = array(
		'Health Fund - Employer Contributions' => 'Health Fund',
		'Hospitality Workforce Partnership' => 'HWP',
	);

	$plugin_types = array(
		'smf_interest' => 'SMF Interest',
		'smf_ld' => 'SMF LD',
	);

	print "Mode: $mode\n";

	// Both plugin types must be registered on this site.
	foreach ($plugin_types as $plugin_type => $plugin_name) {
		if (!sirius_plugin_info('ledger_charge', $plugin_type)) {
			print "STOP: the $plugin_name plugin is not registered on this site. Nothing was changed.\n";
			return;
		}
	}

	// Find each account by exact title. Stop unless exactly one matches.
	$accounts = array();
	foreach ($account_titles as $account_title => $account_label) {
		$sql = "select nid from node where type = 'sirius_ledger_account' and title = :title";
		$stmt = sirius_sql_query($sql, array(':title' => $account_title));
		$nids = array();
		while ($hr = $stmt->fetchAssoc()) { $nids[] = $hr['nid']; }
		if (count($nids) != 1) {
			print "STOP: expected exactly one account titled \"$account_title\", found " . count($nids) . ". Nothing was changed.\n";
			return;
		}
		$accounts[$nids[0]] = $account_label;
		print "Account \"$account_title\" = node $nids[0]\n";
	}

	$count_changed = $count_ok = $count_skipped = 0;
	foreach ($policy_nids as $policy_nid) {
		$policy_node = node_load($policy_nid);
		if (!$policy_node) {
			print "\nPolicy $policy_nid: NOT FOUND, skipped.\n";
			++$count_skipped;
			continue;
		}
		if ($policy_node->type != 'sirius_json_definition') {
			print "\nPolicy $policy_nid: is a \"" . $policy_node->type . "\", not a policy, skipped.\n";
			++$count_skipped;
			continue;
		}
		print "\nPolicy $policy_nid: " . $policy_node->title . "\n";

		$json = sirius_json_get($policy_node);
		if (!is_array($json)) { $json = array(); }
		if (!isset($json['plugins']['ledger_charge']) || !is_array($json['plugins']['ledger_charge'])) { $json['plugins']['ledger_charge'] = array(); }
		if (!isset($json['plugin_settings']) || !is_array($json['plugin_settings'])) { $json['plugin_settings'] = array(); }

		$max_weight = 0;
		foreach ($json['plugins']['ledger_charge'] as $plugin) {
			if (isset($plugin['weight']) && $plugin['weight'] > $max_weight) { $max_weight = $plugin['weight']; }
		}

		$changed = FALSE;
		$used_uuids = array();
		foreach ($accounts as $account_nid => $account_label) {
			foreach ($plugin_types as $plugin_type => $plugin_name) {
				// Look for a plugin of this type already set to this account; failing that, one of this
				// type with no account set yet (for example, added by hand but never configured).
				$found_uuid = $empty_uuid = NULL;
				foreach ($json['plugins']['ledger_charge'] as $uuid => $plugin) {
					if ($plugin['plugin'] != $plugin_type) { continue; }
					if (in_array($uuid, $used_uuids)) { continue; }
					$existing_account = (isset($json['plugin_settings'][$uuid]['account']) ? $json['plugin_settings'][$uuid]['account'] : NULL);
					if ($existing_account == $account_nid) { $found_uuid = $uuid; break; }
					if (!$existing_account && !$empty_uuid) { $empty_uuid = $uuid; }
				}

				if ($found_uuid) {
					$uuid = $found_uuid;
					$what = "already set to $account_label";
				} else if ($empty_uuid) {
					$uuid = $empty_uuid;
					$what = "existing plugin had no account; set to $account_label";
					$json['plugin_settings'][$uuid]['account'] = $account_nid;
					$changed = TRUE;
				} else {
					$uuid = uuid_generate();
					++$max_weight;
					$json['plugins']['ledger_charge'][$uuid] = array(
						'uuid' => $uuid,
						'title' => "$plugin_name - $account_label",
						'plugin' => $plugin_type,
						'weight' => $max_weight,
					);
					$json['plugin_settings'][$uuid]['account'] = $account_nid;
					$what = "ADDED for $account_label";
					$changed = TRUE;
				}
				$used_uuids[] = $uuid;

				$existing_participant = (isset($json['plugin_settings'][$uuid]['participant_type']) ? $json['plugin_settings'][$uuid]['participant_type'] : NULL);
				if ($existing_participant != 'employer') {
					$json['plugin_settings'][$uuid]['participant_type'] = 'employer';
					$what .= "; participant set to EMPLOYER (was " . ($existing_participant ? $existing_participant : 'blank') . ")";
					$changed = TRUE;
				}

				print "  $plugin_name / $account_label: $what\n";
			}
		}

		if (!$changed) {
			print "  No change needed.\n";
			++$count_ok;
			continue;
		}

		++$count_changed;
		if ($mode == 'live') {
			sirius_json_set($policy_node, $json);
			node_save($policy_node);
			print "  Saved.\n";
		} else {
			print "  (Test mode, not saved.)\n";
		}
	}

	print "\nDone. Policies " . ($mode == 'live' ? 'changed' : 'that would change') . ": $count_changed. Already set up: $count_ok. Skipped: $count_skipped.\n";
}

// Sets up the "Interest" and "Liquidated Damages" payment types on this site, and records which
// term is which. Every posting the SMF Interest and SMF LD plugins make carries one of these types,
// and nothing runs (test or live) until this has been done. Safe to run more than once. A type that
// already exists under that exact name is used as it is; one that is missing is created as a charge
// type. Nothing is ever deleted or replaced.
//
// Test (changes nothing, prints what it would do):
// DRUSH_PHP=/usr/bin/php8.2 drush --user=1 php-eval "sirius_require('sirius_smf', 'sirius_smf.oneoff_assessment_plugins.inc'); sirius_smf_oneoff_assessment_payment_types('test');"
//
// Live:
// DRUSH_PHP=/usr/bin/php8.2 drush --user=1 php-eval "sirius_require('sirius_smf', 'sirius_smf.oneoff_assessment_plugins.inc'); sirius_smf_oneoff_assessment_payment_types('live');"
//
// The term ids are stored per site ("domain"), the same way as the live switch and the rates. The
// script prints which one it is working in. If the Interest and LD pages still say the types are
// not set up afterwards, the pages are in a different one: pass its node id as the second argument.

function sirius_smf_oneoff_assessment_payment_types($mode = 'test', $domain_nid = NULL) {
	if ($mode != 'live') { $mode = 'test'; }
	sirius_require('sirius_smf', 'sirius_smf.charge_plugin_assessment.inc');

	if ($domain_nid) { sirius_domain($domain_nid); }
	$domain_nid = sirius_domain_nid();

	print "Mode: $mode\n";
	print "Site (domain): " . ($domain_nid > 0 ? "node $domain_nid" : "none") . "\n";
	print "Stored as: " . sirius_domain_variable_name('sirius_smf_assessment_payment_types') . "\n\n";

	$vocabulary = taxonomy_vocabulary_machine_name_load('sirius_payment_type');
	if (!$vocabulary) {
		print "STOP: the payment type list was not found on this site. Nothing was changed.\n";
		return;
	}

	$stored = sirius_domain_variable_get('sirius_smf_assessment_payment_types', array());
	if (!is_array($stored)) { $stored = array(); }
	$old = $stored;
	$existing = sirius_taxonomy_load('sirius_payment_type', 'tid', 'name');

	$count_problem = 0;
	foreach (Sirius_Smf_Charge_Plugin_Assessment::payment_type_names() as $kind => $name) {
		if (!empty($stored[$kind])) {
			$term = taxonomy_term_load($stored[$kind]);
			if ($term && $term->vocabulary_machine_name == 'sirius_payment_type') {
				print "$name: already set up (term $term->tid, \"$term->name\").\n";
				continue;
			}
			// Earlier postings carry the old term id. Pointing at a new term would make them look like ordinary charges.
			print "$name: PROBLEM. Term $stored[$kind] was recorded for this site but no longer exists. It was NOT replaced, because earlier postings carry that term.\n";
			++$count_problem;
			continue;
		}

		$tids = array();
		foreach ($existing as $tid => $existing_name) {
			if (strcasecmp(trim($existing_name), $name) == 0) { $tids[] = $tid; }
		}
		if (count($tids) > 1) {
			print "$name: PROBLEM. Found " . count($tids) . " payment types with this name (terms " . join(', ', $tids) . "). Nothing was chosen. Remove or rename the extra one, then run again.\n";
			++$count_problem;
			continue;
		}
		if (count($tids) == 1) {
			$stored[$kind] = (int) $tids[0];
			print "$name: a payment type with this name already exists (term $tids[0]). " . ($mode == 'live' ? 'It is now used' : 'It would be used') . " for these postings.\n";
			continue;
		}

		if ($mode != 'live') {
			print "$name: would be CREATED as a charge type.\n";
			$stored[$kind] = 'new';
			continue;
		}

		$term = new stdClass();
		$term->vid = $vocabulary->vid;
		$term->vocabulary_machine_name = 'sirius_payment_type';
		$term->name = $name;
		$term->description = 'Posted by the SMF Interest and LD run.';
		if ($domain_nid > 0 && field_info_instance('taxonomy_term', 'field_sirius_domain', 'sirius_payment_type')) {
			$term->field_sirius_domain['und'][0]['target_id'] = $domain_nid;
		}
		sirius_jsonfield_util_term_json_set($term, array('payment_settings' => array('sign' => 'charge')));
		taxonomy_term_save($term);
		if (empty($term->tid)) {
			print "$name: PROBLEM. The payment type could not be created.\n";
			++$count_problem;
			continue;
		}
		$stored[$kind] = (int) $term->tid;
		print "$name: CREATED (term $term->tid).\n";
	}

	if ($stored == $old) {
		print "\nDone. No change needed." . ($count_problem ? " Problems: $count_problem." : "") . "\n";
		return;
	}

	if ($mode != 'live') {
		print "\nDone. (Test mode, nothing saved.)" . ($count_problem ? " Problems: $count_problem." : "") . "\n";
		return;
	}

	sirius_domain_variable_set('sirius_smf_assessment_payment_types', $stored);
	drupal_static_reset('sirius_smf_assessment_payment_type_list');

	global $user;
	$json = array('smf_assessment_payment_types' => array('uid' => $user->uid, 'user_name' => $user->name, 'ts' => time(), 'old' => $old, 'new' => $stored));
	sirius_log('smf:assessment', 'payment_types', 'Interest and LD payment types set up', '', '', array(), NULL, $json);

	print "\nDone. Saved." . ($count_problem ? " Problems: $count_problem." : "") . "\n";
}
