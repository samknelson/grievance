<?php

/**
 * Worker merge.
 *
 * Merges a duplicate ("from") worker into the worker being kept. Everything
 * that points at the from worker, or at the from worker's contact, is
 * re-pointed at the kept worker / kept contact. The from worker (and, if
 * nothing references it any more, the from contact) is then deleted, with a
 * full JSON copy kept in a log entry.
 *
 * Entry points:
 *   sirius_worker_merge_inventory($worker_nid, $from_worker_nid)
 *     Read-only. Returns what would move, blockers ("errors") and things a
 *     person should look at first ("warnings"). Used by the wizard's preview
 *     step and by test mode.
 *   sirius_worker_merge($worker_nid, $from_worker_nid, $options)
 *     Does the merge in a single database transaction. Returns
 *     array('success' => bool, 'msg' => string). Progress is written to the
 *     minilog.
 *   sirius_worker_merge_cli($worker_nid, $from_worker_nid, $mode)
 *     For drush:
 *       drush --user=1 php-eval "sirius_worker_merge_cli(KEEP_NID, FROM_NID, 'test');"
 *       drush --user=1 php-eval "sirius_worker_merge_cli(KEEP_NID, FROM_NID, 'live');"
 *
 * The UI is the merge wizard (sirius_worker.merge_wizard.inc).
 */

/**
 * Every node-reference field stored in SQL. Node IDs are unique across
 * bundles, so any row in these tables whose target is the from worker's nid
 * (or the from contact's nid) really does point at that node, whichever field
 * it is. Discovering them here means fields added later are covered too.
 */

function sirius_worker_merge_ref_fields() {
	$result = &drupal_static(__FUNCTION__);
	if (isset($result)) { return $result; }

	$result = array();
	foreach (field_info_fields() as $field_name => $field) {
		if ($field['storage']['type'] != 'field_sql_storage') { continue; }
		if ($field['type'] == 'entityreference' && $field['settings']['target_type'] == 'node') {
			$column = $field_name . '_target_id';
		} else if ($field['type'] == 'node_reference') {
			$column = $field_name . '_nid';
		} else {
			continue;
		}
		$result[$field_name] = array(
			'data' => _field_sql_storage_tablename($field),
			'revision' => _field_sql_storage_revision_tablename($field),
			'column' => $column,
		);
	}
	ksort($result);
	return $result;
}

/**
 * Custom (non-field) tables that store worker or contact nids or worker IDs.
 * 'key' is what the column holds:
 *   worker_nid  - the worker's node ID
 *   contact_nid - the contact's node ID
 *   edls_id     - 'I' . the worker's Sirius ID
 * 'action' is what happens to the from worker's rows:
 *   repoint        - update to the kept worker; the table has no unique key on it
 *   repoint_ignore - update where that doesn't break a unique key; rows that
 *                    would collide are reported and left alone
 *   repoint_dedupe - as repoint_ignore, but colliding rows are exact
 *                    duplicates of a row the kept worker already has, so they
 *                    are deleted
 *   cache          - a cache; the from worker's rows are deleted and the kept
 *                    worker's are rebuilt where a rebuild function exists
 */

function sirius_worker_merge_custom_tables() {
	return array(
		'sirius_ledger_ar.ledger_participant' => array(
			'table' => 'sirius_ledger_ar', 'column' => 'ledger_participant', 'key' => 'contact_nid', 'action' => 'repoint',
			'label' => 'Ledger (A/R) entries',
		),
		'sirius_ledger_ar.ledger_reference (worker)' => array(
			'table' => 'sirius_ledger_ar', 'column' => 'ledger_reference', 'key' => 'worker_nid', 'action' => 'repoint',
			'label' => 'Ledger entries referencing the worker',
		),
		'sirius_ledger_ar.ledger_reference (contact)' => array(
			'table' => 'sirius_ledger_ar', 'column' => 'ledger_reference', 'key' => 'contact_nid', 'action' => 'repoint',
			'label' => 'Ledger entries referencing the contact',
		),
		'sirius_trust_wb_scan_changelog.subscriber_worker_nid' => array(
			'table' => 'sirius_trust_wb_scan_changelog', 'column' => 'subscriber_worker_nid', 'key' => 'worker_nid', 'action' => 'repoint',
			'label' => 'Benefit scan change log (as subscriber)',
		),
		'sirius_trust_wb_scan_changelog.dependent_worker_nid' => array(
			'table' => 'sirius_trust_wb_scan_changelog', 'column' => 'dependent_worker_nid', 'key' => 'worker_nid', 'action' => 'repoint',
			'label' => 'Benefit scan change log (as dependent)',
		),
		'sirius_sched.entity_nid' => array(
			'table' => 'sirius_sched', 'column' => 'entity_nid', 'key' => 'worker_nid', 'action' => 'repoint_dedupe',
			'label' => 'Schedule entries',
		),
		'sirius_sched.handler_nid' => array(
			'table' => 'sirius_sched', 'column' => 'handler_nid', 'key' => 'worker_nid', 'action' => 'repoint_dedupe',
			'label' => 'Schedule entries (as handler)',
		),
		'sirius_edls_assignments.worker_id' => array(
			'table' => 'sirius_edls_assignments', 'column' => 'worker_id', 'key' => 'edls_id', 'action' => 'repoint_ignore',
			'label' => 'EDLS assignments',
		),
		'sirius_edls_notifications.worker_id' => array(
			'table' => 'sirius_edls_notifications', 'column' => 'worker_id', 'key' => 'edls_id', 'action' => 'repoint_ignore',
			'label' => 'EDLS notifications',
		),
		'sirius_hours_cache.worker_nid' => array(
			'table' => 'sirius_hours_cache', 'column' => 'worker_nid', 'key' => 'worker_nid', 'action' => 'cache',
			'label' => 'Hours cache (rebuilt)',
		),
		'sirius_dispatch_elig_cache.worker_nid' => array(
			'table' => 'sirius_dispatch_elig_cache', 'column' => 'worker_nid', 'key' => 'worker_nid', 'action' => 'cache',
			'label' => 'Dispatch eligibility cache (cleared)',
		),
	);
}

function sirius_worker_merge_keys($worker_node, $contact_nid) {
	$sirius_id = $worker_node->field_sirius_id['und'][0]['value'];
	return array(
		'worker_nid' => $worker_node->nid,
		'contact_nid' => $contact_nid,
		'edls_id' => ($sirius_id ? 'I' . $sirius_id : NULL),
	);
}

/**
 * Read-only: what would a merge of $from_worker_nid into $worker_nid do?
 */

/************************************************************************************************
 * Messages
 *
 * Blockers ("errors"), warnings and notices are structured, so the wizard can
 * show them as readable cards with small tables, and the log note and the
 * command line can print them as plain text:
 *
 *   array(
 *     'key'     => machine name, e.g. 'ssn_differs'
 *     'title'   => short heading
 *     'text'    => one or two plain sentences
 *     'todo'    => optional: what the person should do
 *     'table'   => optional: array('header' => array(...), 'rows' => array(array(...), ...))
 *                  Each cell is a plain string, or array('text' => ..., 'nid' => ...) for a link.
 *     'private' => optional: TRUE keeps the table out of the log note (for example SSNs)
 *   )
 *
 * Everything is plain text; the wizard escapes it when it renders.
 ************************************************************************************************/

function sirius_worker_merge_msg($key, $title, $text, $extra = array()) {
	return array('key' => $key, 'title' => $title, 'text' => $text) + $extra;
}

function sirius_worker_merge_link_cell($text, $nid) {
	return array('text' => (string) $text, 'nid' => (int) $nid);
}

/**
 * Older wizard records stored messages as HTML strings. Turn those into the
 * structured form.
 */

function sirius_worker_merge_msg_norm($msg) {
	if (is_array($msg)) { return $msg + array('key' => '', 'title' => '', 'text' => ''); }
	return array('key' => '', 'title' => '', 'text' => html_entity_decode(strip_tags($msg), ENT_QUOTES, 'UTF-8'));
}

function sirius_worker_merge_cell_plain($cell) {
	if (is_array($cell)) { return $cell['text'] . (!empty($cell['nid']) ? ' (#' . $cell['nid'] . ')' : ''); }
	return (string) $cell;
}

function sirius_worker_merge_msg_plain($msg, $with_private = TRUE) {
	$msg = sirius_worker_merge_msg_norm($msg);
	$out = ($msg['title'] ? $msg['title'] . ': ' : '') . $msg['text'];
	if (!empty($msg['table']['rows']) && ($with_private || empty($msg['private']))) {
		foreach ($msg['table']['rows'] as $row) {
			$cells = array();
			foreach ($row as $i => $cell) {
				$label = isset($msg['table']['header'][$i]) ? $msg['table']['header'][$i] : '';
				$cells[] = ($label ? "$label: " : '') . sirius_worker_merge_cell_plain($cell);
			}
			$out .= "\n    * " . implode('; ', $cells);
		}
	}
	if (!empty($msg['todo'])) { $out .= "\n    What to do: " . $msg['todo']; }
	return $out;
}

function sirius_worker_merge_msgs_plain($msgs, $with_private = TRUE) {
	$out = array();
	foreach ((array) $msgs as $msg) { $out[] = sirius_worker_merge_msg_plain($msg, $with_private); }
	return implode("\n", $out);
}

function sirius_worker_merge_msg_keys($msgs) {
	$keys = array();
	foreach ((array) $msgs as $msg) { $msg = sirius_worker_merge_msg_norm($msg); $keys[$msg['key']] = TRUE; }
	return $keys;
}

/**
 * '2024-11' -> 'Nov 2024'
 */

function sirius_worker_merge_ym_label($ym) {
	$ts = strtotime($ym . '-01');
	return $ts ? date('M Y', $ts) : $ym;
}

/**
 * array('2025-04','2025-05','2025-06','2026-08') -> 'Apr 2025 to Jun 2025, Aug 2026'
 */

function sirius_worker_merge_ym_ranges($yms) {
	$yms = array_values(array_unique($yms));
	sort($yms);
	$ranges = array();
	$start = $prev = NULL;
	foreach ($yms as $ym) {
		if ($prev && date('Y-m', strtotime("$prev-01 +1 month")) == $ym) { $prev = $ym; continue; }
		if ($start) { $ranges[] = array($start, $prev); }
		$start = $prev = $ym;
	}
	if ($start) { $ranges[] = array($start, $prev); }
	$out = array();
	foreach ($ranges as $r) {
		$out[] = ($r[0] == $r[1]) ? sirius_worker_merge_ym_label($r[0]) : sirius_worker_merge_ym_label($r[0]) . ' to ' . sirius_worker_merge_ym_label($r[1]);
	}
	return implode(', ', $out);
}

function sirius_worker_merge_hours($h) {
	return rtrim(rtrim(number_format((float) $h, 2, '.', ','), '0'), '.');
}

/************************************************************************************************
 * Inventory
 ************************************************************************************************/

function sirius_worker_merge_inventory($worker_nid, $from_worker_nid) {
	$inv = array(
		'worker_nid' => $worker_nid,
		'from_worker_nid' => $from_worker_nid,
		'errors' => array(),
		'warnings' => array(),
		'notices' => array(),
		'items' => array(),
		'collisions' => array(),
		'payperiod_drops' => array(),
		'wym_drops' => array(),
		'employer_nids' => array(),
	);

	// //////////////////////////////////////////////////
	// Basic checks
	// //////////////////////////////////////////////////

	$worker_node = $worker_nid ? node_load($worker_nid, NULL, TRUE) : NULL;
	$from_worker_node = $from_worker_nid ? node_load($from_worker_nid, NULL, TRUE) : NULL;

	$basic = array();
	if (!$worker_node) { $basic[] = t('The worker to keep (#@nid) was not found.', array('@nid' => $worker_nid)); }
	else if ($worker_node->type != 'sirius_worker') { $basic[] = t('Node #@nid (the one to keep) is not a worker.', array('@nid' => $worker_nid)); }
	if (!$from_worker_node) { $basic[] = t('The worker to merge away (#@nid) was not found.', array('@nid' => $from_worker_nid)); }
	else if ($from_worker_node->type != 'sirius_worker') { $basic[] = t('Node #@nid (the one to merge away) is not a worker.', array('@nid' => $from_worker_nid)); }
	if (!$basic && $worker_nid == $from_worker_nid) { $basic[] = t('A worker cannot be merged with themself.'); }
	if (!$basic && $worker_node->field_sirius_domain['und'][0]['target_id'] != $from_worker_node->field_sirius_domain['und'][0]['target_id']) {
		$basic[] = t('The two workers are in different domains.');
	}
	if ($basic) {
		foreach ($basic as $text) { $inv['errors'][] = sirius_worker_merge_msg('basic', t('These two records can\'t be merged'), $text); }
		return sirius_worker_merge_inventory_finish($inv);
	}

	$contact_nid = $worker_node->field_sirius_contact['und'][0]['target_id'];
	$from_contact_nid = $from_worker_node->field_sirius_contact['und'][0]['target_id'];
	if ($contact_nid && $from_contact_nid && $contact_nid == $from_contact_nid) {
		// Shared contact: nothing to re-point on the contact side.
		$from_contact_nid = NULL;
	}
	if ($from_contact_nid && !$contact_nid) {
		$inv['errors'][] = sirius_worker_merge_msg('no_contact', t('The kept worker has no contact record'), t('The duplicate has a contact record but the worker being kept does not, so the duplicate\'s contact information has nowhere to go.'), array(
			'todo' => t('Fix the kept worker\'s contact record first, then reload this page.'),
		));
	}
	$inv['contact_nid'] = $contact_nid;
	$inv['from_contact_nid'] = $from_contact_nid;

	$from_keys = sirius_worker_merge_keys($from_worker_node, $from_contact_nid);
	$keys = sirius_worker_merge_keys($worker_node, $contact_nid);

	foreach (array($worker_node, $from_worker_node) as $tmp) {
		if ($tmp->field_grievance_shop['und'][0]['target_id']) { $inv['employer_nids'][$tmp->field_grievance_shop['und'][0]['target_id']] = TRUE; }
	}

	// //////////////////////////////////////////////////
	// What moves: field references
	// //////////////////////////////////////////////////

	$bundle_names = node_type_get_names();
	$targets = array('worker' => $from_worker_nid);
	if ($from_contact_nid) { $targets['contact'] = $from_contact_nid; }

	foreach (sirius_worker_merge_ref_fields() as $field_name => $field) {
		foreach ($targets as $target_type => $target_nid) {
			$sql = "select entity_type, bundle, count(*) as c from {" . $field['data'] . "} ";
			$sql .= "where " . $field['column'] . " = :nid and deleted = 0 ";
			$sql .= "group by entity_type, bundle ";
			$stmt = db_query($sql, array(':nid' => $target_nid));
			while ($hr = $stmt->fetchAssoc()) {
				// Logins are handled separately (the old one is disabled), so they are not "moved".
				if ($hr['entity_type'] == 'user' && $target_type == 'worker') { continue; }
				// The from worker's own link to its contact is not "moved"; the node is deleted.
				if ($hr['entity_type'] == 'node' && $hr['bundle'] == 'sirius_worker' && $field_name == 'field_sirius_contact' && $target_type == 'contact') {
					$self = db_query("select count(*) from {" . $field['data'] . "} where entity_type = 'node' and entity_id = :nid and " . $field['column'] . " = :target and deleted = 0", array(':nid' => $from_worker_nid, ':target' => $target_nid))->fetchField();
					$hr['c'] -= $self;
					if ($hr['c'] <= 0) { continue; }
				}
				$bundle_label = ($hr['entity_type'] == 'node' && $bundle_names[$hr['bundle']]) ? $bundle_names[$hr['bundle']] : ($hr['entity_type'] == 'user' ? t('Login') : $hr['entity_type'] . ':' . $hr['bundle']);
				$instance = field_info_instance($hr['entity_type'], $field_name, $hr['bundle']);
				$inv['items']["field:$field_name:$target_type:$hr[entity_type]:$hr[bundle]"] = array(
					'label' => "$bundle_label ($field_name)",
					'what' => $bundle_label,
					'via' => ($instance && $instance['label']) ? $instance['label'] : $field_name,
					'points_at' => $target_type,
					'count' => (int) $hr['c'],
				);
			}
		}
	}

	// //////////////////////////////////////////////////
	// What moves: custom tables
	// //////////////////////////////////////////////////

	foreach (sirius_worker_merge_custom_tables() as $key => $spec) {
		if (!db_table_exists($spec['table'])) { continue; }
		$from_value = $from_keys[$spec['key']];
		if (!$from_value) { continue; }
		// Shared value (for example, both workers have the same Sirius ID): nothing moves.
		if ($from_value == $keys[$spec['key']]) { continue; }
		$count = db_query("select count(*) from {" . $spec['table'] . "} where " . $spec['column'] . " = :v", array(':v' => $from_value))->fetchField();
		if (!$count) { continue; }
		$inv['items']["table:$key"] = array(
			'label' => $spec['label'] . " ($key)",
			'what' => $spec['label'],
			'via' => '',
			'cache' => ($spec['action'] == 'cache'),
			'points_at' => ($spec['key'] == 'contact_nid' ? 'contact' : 'worker'),
			'count' => (int) $count,
		);

		if ($spec['action'] == 'repoint_ignore' || $spec['action'] == 'repoint_dedupe') {
			if (!$keys[$spec['key']]) {
				$inv['errors'][] = sirius_worker_merge_msg('no_sirius_id', t('The kept worker has no Sirius ID'), t('The duplicate has @label, which are stored by Sirius ID. The worker being kept has no Sirius ID, so they cannot be moved.', array('@label' => $spec['label'])), array(
					'todo' => t('Give the kept worker a Sirius ID first, then reload this page.'),
				));
				continue;
			}
			$collisions = sirius_worker_merge_table_collisions($spec, $from_value, $keys[$spec['key']]);
			if ($collisions) {
				$inv['collisions'][$key] = $collisions;
				if ($spec['action'] == 'repoint_ignore') {
					$inv['warnings'][] = sirius_worker_merge_msg('edls_collision', t('@label on the same day', array('@label' => $spec['label'])), t('The duplicate has @label on @count day(s) where the kept worker already has one. Those will stay on the old ID.', array('@label' => $spec['label'], '@count' => $collisions)), array(
						'todo' => t('After the merge, fix those @label by hand.', array('@label' => $spec['label'])),
					));
				}
			}
		}
	}

	// //////////////////////////////////////////////////
	// Problems a person needs to look at
	// //////////////////////////////////////////////////

	sirius_worker_merge_check_relationships($inv, $contact_nid, $from_contact_nid);
	sirius_worker_merge_check_benefits($inv, $worker_nid, $from_worker_nid);
	sirius_worker_merge_check_payperiods($inv, $worker_nid, $from_worker_nid);
	sirius_worker_merge_check_worker_months($inv, $worker_nid, $from_worker_nid);
	sirius_worker_merge_check_elections($inv, $worker_nid, $from_worker_nid);
	sirius_worker_merge_check_identity($inv, $worker_node, $from_worker_node);

	$inv['employer_nids'] = array_keys($inv['employer_nids']);
	return sirius_worker_merge_inventory_finish($inv);
}

/**
 * Fingerprint the inventory, so the merge can refuse to run if anything
 * changed between the preview and the click.
 */

function sirius_worker_merge_inventory_finish($inv) {
	$fp = array($inv['worker_nid'], $inv['from_worker_nid'], $inv['errors'], $inv['warnings'], $inv['notices'], $inv['items'], $inv['collisions'], array_keys((array) $inv['payperiod_drops']), array_keys((array) $inv['wym_drops']));
	$inv['fingerprint'] = md5(json_encode($fp));
	return $inv;
}

/**
 * How many of the from worker's rows in a uniquely-keyed table would clash
 * with the kept worker's rows?
 */

function sirius_worker_merge_table_collisions($spec, $from_value, $to_value) {
	$table = $spec['table'];
	$col = $spec['column'];
	if ($table == 'sirius_edls_assignments') {
		$match = "a.assignment_date = b.assignment_date";
	} else if ($table == 'sirius_edls_notifications') {
		$match = "a.employer_nid = b.employer_nid and a.assignment_date = b.assignment_date";
	} else if ($table == 'sirius_sched') {
		$other = ($col == 'entity_nid' ? 'handler_nid' : 'entity_nid');
		$match = "a.$other <=> b.$other and a.start_ts <=> b.start_ts and a.end_ts <=> b.end_ts and a.type <=> b.type";
	} else {
		return 0;
	}
	$sql = "select count(*) from {" . $table . "} a join {" . $table . "} b on $match ";
	$sql .= "where a.$col = :from and b.$col = :to";
	return (int) db_query($sql, array(':from' => $from_value, ':to' => $to_value))->fetchField();
}

/**
 * Relationships between the two contacts would become a contact related to
 * itself. Those are a blocker: delete or fix them first.
 */

function sirius_worker_merge_check_relationships(&$inv, $contact_nid, $from_contact_nid) {
	if (!$contact_nid || !$from_contact_nid) { return; }

	$sql = "select a.entity_id from {field_data_field_sirius_contact} a ";
	$sql .= "join {field_data_field_sirius_contact_alt} b on b.entity_type = 'node' and b.entity_id = a.entity_id and b.deleted = 0 ";
	$sql .= "where a.entity_type = 'node' and a.bundle = 'sirius_contact_relationship' and a.deleted = 0 ";
	$sql .= "and ((a.field_sirius_contact_target_id = :c1 and b.field_sirius_contact_alt_target_id = :c2) ";
	$sql .= "  or (a.field_sirius_contact_target_id = :c2 and b.field_sirius_contact_alt_target_id = :c1)) ";
	$stmt = db_query($sql, array(':c1' => $contact_nid, ':c2' => $from_contact_nid));
	$nids = $stmt->fetchCol();
	if ($nids) {
		$rows = array();
		foreach ($nids as $nid) { $rows[] = array(sirius_worker_merge_link_cell(sirius_node_title($nid), $nid)); }
		$inv['errors'][] = sirius_worker_merge_msg('relationship', t('The two records are related to each other'), t('There is a relationship between these two people. After a merge it would be a person related to themself.'), array(
			'table' => array('header' => array(t('Relationship')), 'rows' => $rows),
			'todo' => t('Delete or end these relationships, then reload this page.'),
		));
	}
}

/**
 * Worker benefits: a benefit where one worker is the dependent and the other
 * is the subscriber would become "covered as their own dependent" (blocker).
 * The same benefit on both records for overlapping dates would be a
 * duplicate (warning).
 */

function sirius_worker_merge_check_benefits(&$inv, $worker_nid, $from_worker_nid) {
	if (!db_table_exists('field_data_field_sirius_trust_subscriber')) { return; }

	$sql = "select w.entity_id as wb_nid, w.field_sirius_worker_target_id as worker_nid, ";
	$sql .= "s.field_sirius_trust_subscriber_target_id as subscriber_nid, ";
	$sql .= "b.field_sirius_trust_benefit_target_id as benefit_nid, ";
	$sql .= "ds.field_sirius_date_start_value as date_start, de.field_sirius_date_end_value as date_end ";
	$sql .= "from {field_data_field_sirius_worker} w ";
	$sql .= "left join {field_data_field_sirius_trust_subscriber} s on s.entity_type = 'node' and s.entity_id = w.entity_id and s.deleted = 0 ";
	$sql .= "left join {field_data_field_sirius_trust_benefit} b on b.entity_type = 'node' and b.entity_id = w.entity_id and b.deleted = 0 ";
	$sql .= "left join {field_data_field_sirius_date_start} ds on ds.entity_type = 'node' and ds.entity_id = w.entity_id and ds.deleted = 0 ";
	$sql .= "left join {field_data_field_sirius_date_end} de on de.entity_type = 'node' and de.entity_id = w.entity_id and de.deleted = 0 ";
	$sql .= "where w.entity_type = 'node' and w.bundle = 'sirius_trust_worker_benefit' and w.deleted = 0 ";
	$sql .= "and w.field_sirius_worker_target_id in (:nids) ";
	$stmt = db_query($sql, array(':nids' => array($worker_nid, $from_worker_nid)));

	$by_worker = array();
	$self = array();
	while ($hr = $stmt->fetchAssoc()) {
		$by_worker[$hr['worker_nid']][] = $hr;
		if ($hr['subscriber_nid'] && $hr['subscriber_nid'] != $hr['worker_nid'] &&
				in_array($hr['subscriber_nid'], array($worker_nid, $from_worker_nid))) {
			$self[] = array(
				sirius_worker_merge_link_cell($hr['benefit_nid'] ? sirius_node_title($hr['benefit_nid']) : t('Benefit'), $hr['wb_nid']),
				sirius_worker_merge_benefit_dates($hr),
			);
		}
	}
	if ($self) {
		$inv['errors'][] = sirius_worker_merge_msg('benefit_self', t('One worker is the other\'s dependent'), t('One of these records is covered as a dependent of the other. After a merge the person would be their own dependent.'), array(
			'table' => array('header' => array(t('Benefit'), t('Dates')), 'rows' => $self),
			'todo' => t('End or delete these dependent benefits, then reload this page.'),
		));
	}

	$rows = array();
	foreach ((array) $by_worker[$from_worker_nid] as $a) {
		foreach ((array) $by_worker[$worker_nid] as $b) {
			if (!$a['benefit_nid'] || $a['benefit_nid'] != $b['benefit_nid']) { continue; }
			if (!sirius_worker_merge_dates_overlap($a['date_start'], $a['date_end'], $b['date_start'], $b['date_end'])) { continue; }
			$rows[] = array(
				sirius_node_title($a['benefit_nid']),
				sirius_worker_merge_link_cell(sirius_worker_merge_benefit_dates($b), $b['wb_nid']),
				sirius_worker_merge_link_cell(sirius_worker_merge_benefit_dates($a), $a['wb_nid']),
			);
		}
	}
	if ($rows) {
		$inv['warnings'][] = sirius_worker_merge_msg('benefit_overlap', t('Same benefit on both records'), t('Both records have the same benefit for overlapping dates. After the merge the kept worker will have both, which will look like double coverage.'), array(
			'table' => array('header' => array(t('Benefit'), t('Kept worker\'s coverage'), t('Duplicate\'s coverage')), 'rows' => $rows),
			'todo' => t('Decide whether to end or delete one of each pair. You can do this before or after the merge.'),
		));
	}
}

function sirius_worker_merge_benefit_dates($hr) {
	$start = $hr['date_start'] ? date('M j, Y', strtotime(substr($hr['date_start'], 0, 10))) : t('no start date');
	$end = $hr['date_end'] ? date('M j, Y', strtotime(substr($hr['date_end'], 0, 10))) : t('ongoing');
	return "$start to $end";
}

function sirius_worker_merge_dates_overlap($a_start, $a_end, $b_start, $b_end) {
	$a_start = $a_start ? substr($a_start, 0, 10) : '0000-00-00';
	$b_start = $b_start ? substr($b_start, 0, 10) : '0000-00-00';
	$a_end = $a_end ? substr($a_end, 0, 10) : '9999-12-31';
	$b_end = $b_end ? substr($b_end, 0, 10) : '9999-12-31';
	return ($a_start <= $b_end) && ($b_start <= $a_end);
}

/**
 * Hours. Pay periods are one per worker, employer and month. Where both
 * workers have one for the same employer and month (Mitchell's rules,
 * 2026-12-03):
 *   - same total hours          -> drop the merged-away worker's pay period
 *   - one is 0, the other isn't -> drop the one with 0 hours (either side)
 *   - both non-zero, different  -> block until someone fixes it by hand
 * Different employers in the same month are not a clash; both are kept.
 * The pay periods to drop are listed in $inv['payperiod_drops'] (nid => info)
 * and deleted by the merge before anything is re-pointed.
 */

function sirius_worker_merge_payperiod_total($pp_nid) {
	$json_value = db_query("select field_sirius_json_value from {field_data_field_sirius_json} where entity_type = 'node' and entity_id = :nid and deleted = 0", array(':nid' => $pp_nid))->fetchField();
	$json = json_decode($json_value, TRUE);
	$total = $json['totals']['hours']['total'];
	return is_numeric($total) ? round((float) $total, 2) : 0.0;
}

function sirius_worker_merge_check_payperiods(&$inv, $worker_nid, $from_worker_nid) {
	$inv['payperiod_drops'] = array();

	$sql = "select w.field_sirius_worker_target_id as worker_nid, w.entity_id as pp_nid, ";
	$sql .= "s.field_grievance_shop_target_id as employer_nid, left(d.field_sirius_date_start_value, 7) as ym ";
	$sql .= "from {field_data_field_sirius_worker} w ";
	$sql .= "left join {field_data_field_grievance_shop} s on s.entity_type = 'node' and s.entity_id = w.entity_id and s.deleted = 0 ";
	$sql .= "left join {field_data_field_sirius_date_start} d on d.entity_type = 'node' and d.entity_id = w.entity_id and d.deleted = 0 ";
	$sql .= "where w.entity_type = 'node' and w.bundle = 'sirius_payperiod' and w.deleted = 0 ";
	$sql .= "and w.field_sirius_worker_target_id in (:nids) ";
	$sql .= "order by ym, employer_nid ";
	$stmt = db_query($sql, array(':nids' => array($worker_nid, $from_worker_nid)));
	$seen = array();
	while ($hr = $stmt->fetchAssoc()) {
		$seen["$hr[employer_nid]|$hr[ym]"][$hr['worker_nid']][] = $hr['pp_nid'];
		if ($hr['employer_nid']) { $inv['employer_nids'][$hr['employer_nid']] = TRUE; }
	}

	$conflicts = array();
	$drops = array();
	foreach ($seen as $key => $by_worker) {
		if (!$by_worker[$worker_nid] || !$by_worker[$from_worker_nid]) { continue; }
		list($employer_nid, $ym) = explode('|', $key);
		$employer_name = $employer_nid ? sirius_node_title($employer_nid) : t('(no employer)');
		$month = sirius_worker_merge_ym_label($ym);

		if (count($by_worker[$worker_nid]) > 1 || count($by_worker[$from_worker_nid]) > 1) {
			$conflicts[] = array($month, $employer_name, implode(', ', $by_worker[$worker_nid]), implode(', ', $by_worker[$from_worker_nid]), t('One of the workers already has more than one pay period for this employer and month.'));
			continue;
		}

		$keep_pp = $by_worker[$worker_nid][0];
		$from_pp = $by_worker[$from_worker_nid][0];
		$keep_hours = sirius_worker_merge_payperiod_total($keep_pp);
		$from_hours = sirius_worker_merge_payperiod_total($from_pp);
		$info = array('ym' => $ym, 'month' => $month, 'employer_nid' => $employer_nid, 'employer' => $employer_name, 'keep_pp' => $keep_pp, 'from_pp' => $from_pp, 'keep_hours' => $keep_hours, 'from_hours' => $from_hours);

		if ($keep_hours == $from_hours) {
			$drops[$from_pp] = $info + array('removed' => 'duplicate', 'result' => t('Same hours on both. The duplicate\'s copy is removed; the kept worker\'s @h hours stay.', array('@h' => sirius_worker_merge_hours($keep_hours))));
		} else if ($from_hours == 0) {
			$drops[$from_pp] = $info + array('removed' => 'duplicate', 'result' => t('The duplicate\'s copy has no hours and is removed. The kept worker\'s @h hours stay.', array('@h' => sirius_worker_merge_hours($keep_hours))));
		} else if ($keep_hours == 0) {
			$drops[$keep_pp] = $info + array('removed' => 'kept', 'result' => t('The kept worker\'s copy has no hours and is removed. The duplicate\'s @h hours move to the kept worker.', array('@h' => sirius_worker_merge_hours($from_hours))));
		} else {
			$conflicts[] = array($month, $employer_name, sirius_worker_merge_link_cell(sirius_worker_merge_hours($keep_hours) . ' hrs', $keep_pp), sirius_worker_merge_link_cell(sirius_worker_merge_hours($from_hours) . ' hrs', $from_pp), t('Both have hours, and they are different.'));
		}
	}

	// Deleting a pay period also deletes the ledger rows that reference it
	// (sirius_ledger_node_delete). The ledger is append-only, so a pay period
	// with ledger rows is never dropped automatically.
	if ($drops && db_table_exists('sirius_ledger_ar')) {
		foreach ($drops as $pp_nid => $info) {
			$n = db_query("select count(*) from {sirius_ledger_ar} where ledger_reference = :nid", array(':nid' => $pp_nid))->fetchField();
			if ($n) {
				$conflicts[] = array($info['month'], $info['employer'], sirius_worker_merge_link_cell(sirius_worker_merge_hours($info['keep_hours']) . ' hrs', $info['keep_pp']), sirius_worker_merge_link_cell(sirius_worker_merge_hours($info['from_hours']) . ' hrs', $info['from_pp']),
					t('The copy that would be removed (#@nid) has @n ledger row(s), and removing it would delete those charges or payments.', array('@nid' => $pp_nid, '@n' => $n)));
				unset($drops[$pp_nid]);
			}
		}
	}

	if ($conflicts) {
		$inv['errors'][] = sirius_worker_merge_msg('payperiod_conflict', t('Pay periods that need fixing by hand'), t('Both workers have a pay period for the same employer and month, and the wizard can\'t safely pick one.'), array(
			'table' => array('header' => array(t('Month'), t('Employer'), t('Kept worker'), t('Duplicate'), t('Problem')), 'rows' => $conflicts),
			'todo' => t('Correct the hours so that only one of each pair has hours (or both match), then reload this page.'),
		));
	}
	if ($drops) {
		$inv['payperiod_drops'] = $drops;
		$rows = array();
		foreach ($drops as $pp_nid => $info) {
			$rows[] = array($info['month'], $info['employer'], sirius_worker_merge_hours($info['keep_hours']), sirius_worker_merge_hours($info['from_hours']), $info['result']);
		}
		$inv['notices'][] = sirius_worker_merge_msg('payperiod_drops', t('Duplicate pay periods will be removed'), format_plural(count($drops), 'In 1 month both workers have a pay period with the same employer. No hours are lost: only an empty or identical copy is removed, and a copy is saved in the merge log.', 'In @count months both workers have a pay period with the same employer. No hours are lost: only empty or identical copies are removed, and copies are saved in the merge log.'), array(
			'table' => array('header' => array(t('Month'), t('Employer'), t('Kept worker\'s hours'), t('Duplicate\'s hours'), t('What happens')), 'rows' => $rows),
		));
	}
}

/**
 * SMF worker months: one per worker per month, and code that reads them takes
 * the first one it finds. Where both workers have a month, the kept worker's
 * record stays and the merged-away worker's copy is dropped (Mitchell's
 * ruling, 2026-12-03). Months only the merged-away worker has move over.
 * The records to drop are listed in $inv['wym_drops'].
 */

function sirius_worker_merge_check_worker_months(&$inv, $worker_nid, $from_worker_nid) {
	$inv['wym_drops'] = array();

	$sql = "select w.field_sirius_worker_target_id as worker_nid, w.entity_id as wym_nid, left(d.field_sirius_date_start_value, 7) as ym ";
	$sql .= "from {field_data_field_sirius_worker} w ";
	$sql .= "join {field_data_field_sirius_date_start} d on d.entity_type = 'node' and d.entity_id = w.entity_id and d.deleted = 0 ";
	$sql .= "where w.entity_type = 'node' and w.bundle = 'smf_worker_month' and w.deleted = 0 ";
	$sql .= "and w.field_sirius_worker_target_id in (:nids) ";
	$sql .= "order by ym ";
	$stmt = db_query($sql, array(':nids' => array($worker_nid, $from_worker_nid)));
	$by_month = array();
	while ($hr = $stmt->fetchAssoc()) {
		$by_month[$hr['ym']][$hr['worker_nid']][] = $hr['wym_nid'];
	}

	$months = array();
	$moving = array();
	foreach ($by_month as $ym => $by_worker) {
		if ($by_worker[$from_worker_nid] && !$by_worker[$worker_nid]) { $moving[] = $ym; }
		if (!$by_worker[$worker_nid] || !$by_worker[$from_worker_nid]) { continue; }
		$months[] = $ym;
		foreach ($by_worker[$from_worker_nid] as $wym_nid) { $inv['wym_drops'][$wym_nid] = $ym; }
	}
	if ($months) {
		$text = format_plural(count($months), 'Both workers have an SMF worker month for 1 month: @months. The kept worker\'s record stays and the duplicate\'s copy is removed (a copy is saved in the merge log).', 'Both workers have an SMF worker month for @count months: @months. The kept worker\'s records stay and the duplicate\'s copies are removed (copies are saved in the merge log).', array('@months' => sirius_worker_merge_ym_ranges($months)));
		if ($moving) {
			$text .= ' ' . format_plural(count($moving), 'The 1 month only the duplicate has (@months) moves to the kept worker.', 'The @count months only the duplicate has (@months) move to the kept worker.', array('@months' => sirius_worker_merge_ym_ranges($moving)));
		}
		$inv['notices'][] = sirius_worker_merge_msg('wym_overlap', t('SMF worker months the kept worker already has'), $text);
	}
}

/**
 * Elections: after the merge, more than one active election on the kept
 * worker needs a person to end-date the earlier one (runbook hand step 1).
 */

function sirius_worker_merge_check_elections(&$inv, $worker_nid, $from_worker_nid) {
	$sql = "select w.entity_id, w.field_sirius_worker_target_id as worker_nid from {field_data_field_sirius_worker} w ";
	$sql .= "join {field_data_field_sirius_active} a on a.entity_type = 'node' and a.entity_id = w.entity_id and a.deleted = 0 ";
	$sql .= "where w.entity_type = 'node' and w.bundle = 'sirius_trust_worker_election' and w.deleted = 0 ";
	$sql .= "and a.field_sirius_active_value = 'Yes' and w.field_sirius_worker_target_id in (:nids) ";
	$rows = array();
	$stmt = db_query($sql, array(':nids' => array($worker_nid, $from_worker_nid)));
	while ($hr = $stmt->fetchAssoc()) {
		$rows[] = array(sirius_worker_merge_link_cell(sirius_node_title($hr['entity_id']), $hr['entity_id']), ($hr['worker_nid'] == $worker_nid ? t('Kept worker') : t('Duplicate')));
	}
	if (count($rows) > 1) {
		$inv['warnings'][] = sirius_worker_merge_msg('elections', t('@n active elections', array('@n' => count($rows))), t('After the merge the kept worker will have @n active elections. Only one should be active.', array('@n' => count($rows))), array(
			'table' => array('header' => array(t('Election'), t('Currently on')), 'rows' => $rows),
			'todo' => t('After the merge, end the earlier election the day before the later one starts, and add any missing dependents to the one that stays.'),
		));
	}
}

/**
 * Identity and login differences, so nobody merges two different people.
 */

function sirius_worker_merge_check_identity(&$inv, $worker_node, $from_worker_node) {
	$raw_ssn = $worker_node->field_sirius_ssn['und'][0]['value'];
	$raw_from_ssn = $from_worker_node->field_sirius_ssn['und'][0]['value'];
	$ssn = preg_replace('/[^0-9]/', '', $raw_ssn);
	$from_ssn = preg_replace('/[^0-9]/', '', $raw_from_ssn);
	if ($ssn && $from_ssn && $ssn != $from_ssn) {
		$fmt = function_exists('sirius_ssn_format') ? 'sirius_ssn_format' : NULL;
		$inv['warnings'][] = sirius_worker_merge_msg('ssn_differs', t('SSNs don\'t match'), t('The two records have different Social Security numbers. Make sure they really are the same person.'), array(
			'table' => array('header' => array(t('Kept worker'), t('Duplicate')), 'rows' => array(array(
				($fmt ? ($fmt($raw_ssn) ?: $raw_ssn) : $raw_ssn),
				($fmt ? ($fmt($raw_from_ssn) ?: $raw_from_ssn) : $raw_from_ssn),
			))),
			'private' => TRUE,
		));
	}

	$dob = substr($worker_node->field_sirius_dob['und'][0]['value'], 0, 10);
	$from_dob = substr($from_worker_node->field_sirius_dob['und'][0]['value'], 0, 10);
	if ($dob && $from_dob && $dob != $from_dob) {
		$inv['warnings'][] = sirius_worker_merge_msg('dob_differs', t('Dates of birth don\'t match'), t('The two records have different dates of birth. Make sure they really are the same person.'), array(
			'table' => array('header' => array(t('Kept worker'), t('Duplicate')), 'rows' => array(array(date('M j, Y', strtotime($dob)), date('M j, Y', strtotime($from_dob))))),
			'private' => TRUE,
		));
	}

	$from_user = sirius_worker_get_user($from_worker_node->nid);
	if ($from_user) {
		$user = sirius_worker_get_user($worker_node->nid);
		if ($user) {
			$inv['notices'][] = sirius_worker_merge_msg('login_both', t('The duplicate\'s login will be turned off'), t('Both records have a login. The kept worker keeps theirs (@keep). The duplicate\'s login (@name) will be turned off.', array('@keep' => $user->name, '@name' => $from_user->name)));
		} else {
			$inv['warnings'][] = sirius_worker_merge_msg('login_only_dup', t('Only the duplicate has a login'), t('The duplicate\'s login (@name) will be turned off, so the kept worker will have no login.', array('@name' => $from_user->name)), array(
				'todo' => t('After the merge, create a login for the kept worker if they need one.'),
			));
		}
	}

	$from_sirius_id = $from_worker_node->field_sirius_id['und'][0]['value'];
	if ($from_sirius_id && $from_sirius_id != $worker_node->field_sirius_id['und'][0]['value']) {
		$inv['notices'][] = sirius_worker_merge_msg('sirius_id_retired', t('The duplicate\'s Sirius ID goes away'), t('Sirius ID @id belongs to the duplicate and will no longer exist after the merge. The kept worker\'s Sirius ID (@keep) is unchanged.', array('@id' => $from_sirius_id, '@keep' => $worker_node->field_sirius_id['und'][0]['value'] ?: t('none'))), array(
			'todo' => t('Let anyone outside Sirius who uses ID @id know about the merge, including the S2 nightly sync.', array('@id' => $from_sirius_id)),
		));
	}
}

/************************************************************************************************
 * Balances
 *
 * Ledger balances (sum of ledger_amount from sirius_ledger_ar, by participant
 * and account) for both workers' contacts and every employer either worker
 * has pay periods with. Taken before and after the merge, to show that no
 * charges were added.
 ************************************************************************************************/

function sirius_worker_merge_balances($participants) {
	$participants = array_values(array_filter(array_unique($participants)));
	$result = array();
	if (!$participants || !db_table_exists('sirius_ledger_ar')) { return $result; }
	$stmt = db_query("select ledger_participant, ledger_account, sum(ledger_amount) as amt, count(*) as n from {sirius_ledger_ar} where ledger_participant in (:p) group by ledger_participant, ledger_account", array(':p' => $participants));
	while ($hr = $stmt->fetchAssoc()) {
		$result[$hr['ledger_participant']][$hr['ledger_account']] = array('amt' => round((float) $hr['amt'], 2), 'n' => (int) $hr['n']);
	}
	return $result;
}

/**
 * Compare before and after. Returns array('rows' => ..., 'changed' => bool).
 * Worker rows combine both contacts' "before" against the kept contact's
 * "after", since the duplicate's entries move to the kept worker.
 */

function sirius_worker_merge_balance_report($before, $after, $contact_nid, $from_contact_nid, $employer_nids) {
	$report = array('employers' => array(), 'worker' => array(), 'changed' => FALSE);

	foreach ($employer_nids as $employer_nid) {
		$accounts = array_unique(array_merge(array_keys((array) $before[$employer_nid]), array_keys((array) $after[$employer_nid])));
		foreach ($accounts as $account_nid) {
			$b = (float) $before[$employer_nid][$account_nid]['amt'];
			$a = (float) $after[$employer_nid][$account_nid]['amt'];
			$report['employers'][] = array('employer_nid' => $employer_nid, 'employer' => sirius_node_title($employer_nid), 'account_nid' => $account_nid, 'account' => sirius_worker_merge_account_name($account_nid), 'before' => $b, 'after' => $a);
			if (round($a - $b, 2) != 0) { $report['changed'] = TRUE; }
		}
	}

	$accounts = array();
	foreach (array($contact_nid, $from_contact_nid) as $c) {
		if (!$c) { continue; }
		foreach (array_keys((array) $before[$c]) as $acct) { $accounts[$acct] = TRUE; }
		foreach (array_keys((array) $after[$c]) as $acct) { $accounts[$acct] = TRUE; }
	}
	foreach (array_keys($accounts) as $account_nid) {
		$kb = (float) $before[$contact_nid][$account_nid]['amt'];
		$db = $from_contact_nid ? (float) $before[$from_contact_nid][$account_nid]['amt'] : 0;
		$ka = (float) $after[$contact_nid][$account_nid]['amt'];
		$da = $from_contact_nid ? (float) $after[$from_contact_nid][$account_nid]['amt'] : 0;
		$report['worker'][] = array('account_nid' => $account_nid, 'account' => sirius_worker_merge_account_name($account_nid), 'keep_before' => $kb, 'from_before' => $db, 'after' => $ka + $da);
		if (round(($ka + $da) - ($kb + $db), 2) != 0) { $report['changed'] = TRUE; }
	}
	return $report;
}

function sirius_worker_merge_account_name($account_nid) {
	$title = sirius_node_title($account_nid);
	return $title ? $title : t('Account #@nid', array('@nid' => $account_nid));
}

function sirius_worker_merge_money($amt) {
	$amt = round((float) $amt, 2);
	return ($amt < 0 ? '-$' : '$') . number_format(abs($amt), 2);
}

/************************************************************************************************
 * The merge
 *
 * $options:
 *   'fingerprint' - if set, refuse to run unless the inventory still matches.
 *   'allow_warnings' - must be TRUE if the inventory has warnings.
 *   'note' - the staff member's reason, written to the kept worker's log.
 ************************************************************************************************/

function sirius_worker_merge($worker_nid, $from_worker_nid, $options = array()) {
	if (!isset($options['allow_warnings'])) { $options['allow_warnings'] = FALSE; }

	if (!lock_acquire('sirius_worker_merge', 900)) {
		return array('success' => FALSE, 'msg' => t('Another merge is running. Try again in a few minutes.'));
	}

	try {
		$result = sirius_worker_merge_locked($worker_nid, $from_worker_nid, $options);
	} catch (Exception $e) {
		// The database was rolled back, but objects cached in memory during the
		// attempt (users, nodes) were not. Drop them.
		entity_get_controller('node')->resetCache();
		entity_get_controller('user')->resetCache();
		watchdog_exception('sirius_worker_merge', $e);
		sirius_minilog('Merge failed and was rolled back: ' . $e->getMessage(), 'error');
		$result = array('success' => FALSE, 'msg' => t('Merge failed and nothing was changed: !msg', array('!msg' => $e->getMessage())));
	}

	lock_release('sirius_worker_merge');
	return $result;
}

function sirius_worker_merge_locked($worker_nid, $from_worker_nid, $options) {
	$inv = sirius_worker_merge_inventory($worker_nid, $from_worker_nid);
	if ($inv['errors']) {
		foreach ($inv['errors'] as $error) { sirius_minilog(sirius_worker_merge_msg_plain($error, FALSE), 'error'); }
		$first = sirius_worker_merge_msg_norm($inv['errors'][0]);
		return array('success' => FALSE, 'msg' => t('The merge is blocked: !msg', array('!msg' => ($first['title'] ? $first['title'] . '. ' : '') . $first['text'])));
	}
	if ($options['fingerprint'] && $options['fingerprint'] != $inv['fingerprint']) {
		sirius_minilog('The records changed since the preview.', 'error');
		return array('success' => FALSE, 'msg' => t('The records changed since the preview. Review the preview again before merging.'));
	}
	if ($inv['warnings'] && !$options['allow_warnings']) {
		return array('success' => FALSE, 'msg' => t('There are warnings to review before merging.'));
	}

	global $user;
	$worker_node = node_load($worker_nid, NULL, TRUE);
	$from_worker_node = node_load($from_worker_nid, NULL, TRUE);
	$contact_nid = $inv['contact_nid'];
	$from_contact_nid = $inv['from_contact_nid'];
	$from_contact_node = $from_contact_nid ? node_load($from_contact_nid, NULL, TRUE) : NULL;
	$keys = sirius_worker_merge_keys($worker_node, $contact_nid);
	$from_keys = sirius_worker_merge_keys($from_worker_node, $from_contact_nid);
	$note = isset($options['note']) ? $options['note'] : '';

	sirius_minilog("Merging worker #$from_worker_nid (" . $from_worker_node->title . ") into #$worker_nid (" . $worker_node->title . ")");

	// Ledger participants and accounts to recompute after the move.
	$ledger_accounts = array();
	if ($from_contact_nid && db_table_exists('sirius_ledger_ar')) {
		$ledger_accounts = db_query("select distinct ledger_account from {sirius_ledger_ar} where ledger_participant in (:p)", array(':p' => array($contact_nid, $from_contact_nid)))->fetchCol();
	}

	// Ledger baseline and balances before, for the no-new-charges check.
	$participants = array_merge(array_filter(array($contact_nid, $from_contact_nid)), $inv['employer_nids']);
	$ledger_baseline = NULL;
	if (db_table_exists('sirius_ledger_ar')) {
		$ledger_baseline = (int) db_query("select max(ledger_id) from {sirius_ledger_ar}")->fetchField();
	}
	$balances_before = sirius_worker_merge_balances($participants);

	$report = array(
		'kept' => array('nid' => $worker_nid, 'name' => $worker_node->title, 'sirius_id' => $worker_node->field_sirius_id['und'][0]['value']),
		'removed' => array(
			'nid' => $from_worker_nid,
			'name' => $from_worker_node->title,
			'sirius_id' => $from_worker_node->field_sirius_id['und'][0]['value'],
			'contact_nid' => $from_contact_nid,
			'contact_deleted' => FALSE,
		),
		'by' => $user->name,
		'ts' => time(),
		'note' => $note,
		'items' => $inv['items'],
		'payperiod_drops' => $inv['payperiod_drops'],
		'wym_months' => array_values(array_unique($inv['wym_drops'])),
		'warnings' => $inv['warnings'],
		'notices' => $inv['notices'],
		'login_disabled' => NULL,
		'edls_left' => array(),
		'after_steps' => sirius_worker_merge_after_steps($inv),
	);

	$touched = array();
	$txn = db_transaction();
	try {
		// //////////////////////////////////////////////////
		// 1. Snapshot first, so the log is there if anything is kept
		// //////////////////////////////////////////////////

		$dropped_payperiods = array();
		foreach (array_keys((array) $inv['payperiod_drops']) as $pp_nid) {
			$dropped_payperiods[$pp_nid] = node_load($pp_nid, NULL, TRUE);
		}

		$dropped_worker_months = array();
		foreach (array_keys((array) $inv['wym_drops']) as $wym_nid) {
			$dropped_worker_months[$wym_nid] = node_load($wym_nid, NULL, TRUE);
		}

		$snapshot = array(
			'merge' => array(
				'kept_worker_nid' => $worker_nid,
				'kept_contact_nid' => $contact_nid,
				'from_worker_nid' => $from_worker_nid,
				'from_contact_nid' => $from_contact_nid,
				'from_sirius_id' => $from_worker_node->field_sirius_id['und'][0]['value'],
				'kept_sirius_id' => $worker_node->field_sirius_id['und'][0]['value'],
				'inventory' => array('items' => $inv['items'], 'warnings' => $inv['warnings'], 'notices' => $inv['notices'], 'collisions' => $inv['collisions']),
				'balances_before' => $balances_before,
				'note' => $note,
				'after_steps' => $report['after_steps'],
			),
			'from_worker_node' => $from_worker_node,
			'from_contact_node' => $from_contact_node,
			'dropped_payperiods' => $dropped_payperiods,
			'dropped_worker_months' => $dropped_worker_months,
		);
		$note_text = sirius_worker_merge_note_text($inv, $worker_node, $from_worker_node, $note, $balances_before);
		sirius_log(
			'sirius_worker',
			'merge',
			'Merged duplicate worker ' . $from_worker_node->title . " (#$from_worker_nid) into this worker",
			$note_text,
			'',
			array($worker_nid),
			NULL,
			$snapshot
		);
		sirius_minilog('Wrote a log note on the kept worker recording the merge, with copies of the old worker and contact records.');

		// A short public comment on the kept worker, like a quicklog entry,
		// so staff reading the worker's log see the merge and who did it.
		list($ql_category, $ql_type) = sirius_worker_merge_quicklog_category_type();
		$ql_text = sirius_worker_merge_quicklog_text($from_worker_node, $note);
		sirius_log($ql_category, $ql_type, $ql_text, $ql_text, NULL, array($worker_nid), array());
		$report['quicklog'] = "$ql_category / $ql_type";
		sirius_minilog("Added a $ql_category / $ql_type comment to the kept worker's log.");

		// //////////////////////////////////////////////////
		// 1b. Drop duplicate pay periods and worker months
		// //////////////////////////////////////////////////

		foreach ($inv['payperiod_drops'] as $pp_nid => $info) {
			node_delete($pp_nid);
			sirius_minilog("Deleted pay period #$pp_nid ($info[month], $info[employer]): $info[result]");
		}

		foreach ($inv['wym_drops'] as $wym_nid => $ym) {
			node_delete($wym_nid);
			sirius_minilog("Deleted the duplicate's SMF worker month #$wym_nid ($ym); the kept worker already has one.");
		}

		// //////////////////////////////////////////////////
		// 2. Disable the old login
		// //////////////////////////////////////////////////

		$from_user = sirius_worker_get_user($from_worker_nid);
		if ($from_user) {
			$report['login_disabled'] = $from_user->name;
			$from_user->status = 0;
			unset($from_user->field_sirius_worker['und']);
			$from_user->name = $from_worker_node->title . ' disabled ' . date('YmdHis');
			$from_user->mail = 'disabled_' . $from_worker_nid . '_' . date('YmdHis') . '@' . variable_get('sirius_worker_dummy_domain', 'nodomain.com');
			user_save($from_user);
			sirius_minilog("Disabled user #" . $from_user->uid);
		}

		// //////////////////////////////////////////////////
		// 3. Re-point field references
		// //////////////////////////////////////////////////

		$moves = array(array($from_worker_nid, $worker_nid, 'worker'));
		if ($from_contact_nid) { $moves[] = array($from_contact_nid, $contact_nid, 'contact'); }

		foreach (sirius_worker_merge_ref_fields() as $field_name => $field) {
			foreach ($moves as $move) {
				list($from_nid, $to_nid, $what) = $move;

				$stmt = db_query("select distinct entity_type, entity_id from {" . $field['data'] . "} where " . $field['column'] . " = :from", array(':from' => $from_nid));
				$found = FALSE;
				while ($hr = $stmt->fetchAssoc()) {
					$touched[$hr['entity_type']][$hr['entity_id']] = TRUE;
					$found = TRUE;
				}
				if (!$found) { continue; }

				foreach (array($field['data'], $field['revision']) as $table) {
					$count = db_update($table)
						->fields(array($field['column'] => $to_nid))
						->condition($field['column'], $from_nid)
						->execute();
					if ($count) { sirius_minilog("$table: re-pointed $count row(s) from $what #$from_nid to #$to_nid"); }
				}
			}
		}

		// //////////////////////////////////////////////////
		// 4. Custom tables
		// //////////////////////////////////////////////////

		foreach (sirius_worker_merge_custom_tables() as $key => $spec) {
			if (!db_table_exists($spec['table'])) { continue; }
			$from_value = $from_keys[$spec['key']];
			$to_value = $keys[$spec['key']];
			if (!$from_value) { continue; }
			if ($from_value == $to_value) { continue; }
			$table = $spec['table'];
			$col = $spec['column'];

			if ($spec['action'] == 'cache') {
				$count = db_delete($table)->condition($col, $from_value)->execute();
				if ($count) { sirius_minilog("$table: cleared $count cached row(s) for the old worker"); }
				continue;
			}

			if ($spec['action'] == 'repoint') {
				$count = db_update($table)->fields(array($col => $to_value))->condition($col, $from_value)->execute();
				if ($count) { sirius_minilog("$table.$col: re-pointed $count row(s)"); }
				continue;
			}

			// repoint_ignore / repoint_dedupe: skip rows that would break a unique key.
			$count = db_query("update ignore {" . $table . "} set $col = :to where $col = :from", array(':to' => $to_value, ':from' => $from_value))->rowCount();
			if ($count) { sirius_minilog("$table.$col: re-pointed $count row(s)"); }
			$left = db_query("select count(*) from {" . $table . "} where $col = :from", array(':from' => $from_value))->fetchField();
			if ($left) {
				if ($spec['action'] == 'repoint_dedupe') {
					db_delete($table)->condition($col, $from_value)->execute();
					sirius_minilog("$table.$col: deleted $left row(s) that duplicated rows the kept worker already had");
				} else {
					$report['edls_left'][$spec['label']] = $left;
					sirius_minilog("$table.$col: left $left row(s) on the old ID because the kept worker already has a row for the same day. Fix these by hand.", 'warning');
				}
			}
		}

		// //////////////////////////////////////////////////
		// 5. Delete the old worker, and the old contact if nothing uses it
		// //////////////////////////////////////////////////

		node_delete($from_worker_nid);
		sirius_minilog("Deleted worker node #$from_worker_nid");

		if ($from_contact_nid) {
			$remaining = sirius_worker_merge_count_refs($from_contact_nid);
			if (db_table_exists('sirius_ledger_ar')) {
				$remaining += db_query("select count(*) from {sirius_ledger_ar} where ledger_participant = :c", array(':c' => $from_contact_nid))->fetchField();
			}
			if ($remaining) {
				sirius_minilog("Kept contact node #$from_contact_nid because $remaining reference(s) to it remain.", 'warning');
			} else {
				node_delete($from_contact_nid);
				$report['removed']['contact_deleted'] = TRUE;
				sirius_minilog("Deleted contact node #$from_contact_nid");
			}
		}

		$remaining = sirius_worker_merge_count_refs($from_worker_nid);
		if ($remaining) {
			throw new Exception("$remaining reference(s) to the old worker remain after re-pointing.");
		}

		// //////////////////////////////////////////////////
		// 6. Caches, balances, re-save (still inside the transaction, so
		//    the ledger check below covers them too)
		// //////////////////////////////////////////////////

		sirius_worker_merge_clear_caches($touched);

		if ($from_contact_nid && $ledger_accounts && function_exists('sirius_ledger_balance_update')) {
			sirius_ledger_balance_purge($from_contact_nid);
			foreach ($ledger_accounts as $account_nid) { sirius_ledger_balance_update($contact_nid, $account_nid); }
			sirius_minilog('Recomputed ledger balances for ' . count($ledger_accounts) . ' account(s).');
		}

		if (function_exists('sirius_hour_cache_set_worker')) {
			sirius_hour_cache_set_worker($worker_nid);
			sirius_minilog("Rebuilt the hours cache for #$worker_nid");
		}

		$worker_node = node_load($worker_nid, NULL, TRUE);
		node_save($worker_node);
		sirius_minilog("Re-saved worker node #$worker_nid");

		// //////////////////////////////////////////////////
		// 7. No new charges. The merge never saves a pay period (references
		//    are moved with SQL), so the hourly charge plugin should not run.
		//    If anything wrote ledger rows for these two people or their
		//    employers during the merge, or any balance moved, undo it all.
		// //////////////////////////////////////////////////

		if ($ledger_baseline !== NULL) {
			$new_rows = 0;
			if ($participants) {
				$new_rows = db_query("select count(*) from {sirius_ledger_ar} where ledger_id > :base and ledger_participant in (:p)", array(':base' => $ledger_baseline, ':p' => $participants))->fetchField();
			}
			if ($new_rows) {
				throw new Exception("$new_rows new ledger row(s) were written for this worker or their employers during the merge. Nothing was changed.");
			}
			$balances_after = sirius_worker_merge_balances($participants);
			$report['balances'] = sirius_worker_merge_balance_report($balances_before, $balances_after, $contact_nid, $from_contact_nid, $inv['employer_nids']);
			if ($report['balances']['changed']) {
				throw new Exception("A ledger balance changed during the merge. Nothing was changed.");
			}
			sirius_minilog('Ledger check: no new charges were written and every balance is unchanged.');
		}
	} catch (Exception $e) {
		$txn->rollback();
		throw $e;
	}
	unset($txn);

	return array('success' => TRUE, 'msg' => t('Records merged.'), 'report' => $report);
}

/**
 * The category and type for the public comment. Uses the "Comment / Public"
 * entry from the worker quicklog options (Sirius log quicklog config), so it
 * matches what staff pick by hand; falls back to comment / public.
 */

function sirius_worker_merge_quicklog_category_type() {
	$name = 'sirius_log_quicklog_sirius_worker_options';
	$str = function_exists('sirius_domain_variable_get') ? sirius_domain_variable_get($name, '') : variable_get($name, '');
	foreach (explode("\n", $str) as $line) {
		$parts = array_map('trim', explode('|', $line));
		if (count($parts) < 2) { continue; }
		$title = isset($parts[2]) ? $parts[2] : '';
		if (strtolower($parts[0]) != 'comment') { continue; }
		if (strtolower($parts[1]) == 'public' || stripos($title, 'public') !== FALSE) { return array($parts[0], $parts[1]); }
	}
	return array('comment', 'public');
}

function sirius_worker_merge_quicklog_text($from_worker_node, $note) {
	global $user;
	$text = 'Duplicate worker record merged into this one by ' . $user->name . ' on ' . date('M j, Y') . '. ';
	$text .= 'Removed duplicate: ' . $from_worker_node->title . ' (Sirius ID ' . ($from_worker_node->field_sirius_id['und'][0]['value'] ?: 'none') . ').';
	if ($note) { $text .= ' Reason: ' . $note; }
	return $text;
}

/**
 * Hand steps that are still needed after this merge (from the CLI runbook,
 * step 9), as plain sentences.
 */

function sirius_worker_merge_after_steps($inv) {
	$keys = sirius_worker_merge_msg_keys(array_merge((array) $inv['warnings'], (array) $inv['notices']));
	$steps = array();
	if (isset($keys['elections'])) {
		$steps[] = t('Elections: end the earlier active election the day before the later one starts, and add any missing dependents to the one that stays.');
	}
	if (isset($keys['benefit_overlap'])) {
		$steps[] = t('Benefits: end or delete one of each overlapping pair of the same benefit.');
	}
	if (isset($keys['edls_collision'])) {
		$steps[] = t('EDLS: fix the assignments left on the old ID.');
	}
	if (isset($keys['login_only_dup'])) {
		$steps[] = t('Login: create a login for the kept worker if they need one.');
	}
	if (isset($keys['sirius_id_retired'])) {
		foreach ((array) $inv['notices'] as $msg) {
			$msg = sirius_worker_merge_msg_norm($msg);
			if ($msg['key'] == 'sirius_id_retired' && !empty($msg['todo'])) { $steps[] = t('Sirius ID: @todo', array('@todo' => $msg['todo'])); }
		}
	}
	$steps[] = t('Beneficiaries: check that the kept worker\'s beneficiary designations are right.');
	$steps[] = t('Coverage: send any coverage gaps or dual coverage the merge exposed to the benefits team, then rescan the kept worker for the affected months only.');
	return $steps;
}

/**
 * The readable note written to the kept worker's log.
 */

function sirius_worker_merge_note_text($inv, $worker_node, $from_worker_node, $staff_note, $balances_before = array()) {
	global $user;
	$ssn = preg_replace('/[^0-9]/', '', $from_worker_node->field_sirius_ssn['und'][0]['value']);
	$lines = array();
	$lines[] = 'Merged by ' . $user->name . ' on ' . date('Y-m-d H:i') . '.';
	$lines[] = 'Deleted duplicate: ' . $from_worker_node->title . ' (node #' . $from_worker_node->nid
		. ', Sirius ID ' . ($from_worker_node->field_sirius_id['und'][0]['value'] ?: 'none')
		. ', SSN ending ' . ($ssn ? substr($ssn, -4) : 'none') . ').';
	if ($staff_note) { $lines[] = 'Reason: ' . $staff_note; }

	$moved = sirius_worker_merge_items_grouped($inv['items']);
	if ($moved) {
		$lines[] = '';
		$lines[] = 'Moved to this worker:';
		foreach ($moved as $row) { $lines[] = '- ' . $row['what'] . ': ' . $row['count']; }
	}
	foreach (array('Warnings reviewed' => $inv['warnings'], 'Also done' => $inv['notices']) as $title => $msgs) {
		if (!$msgs) { continue; }
		$lines[] = '';
		$lines[] = $title . ':';
		foreach ($msgs as $msg) { $lines[] = '- ' . sirius_worker_merge_msg_plain($msg, FALSE); }
	}

	$lines[] = '';
	$lines[] = 'Charges: no charges were added. The merge checks every balance below before and after, and undoes itself if anything changes.';
	$employer_nids = array_flip((array) $inv['employer_nids']);
	foreach ($balances_before as $participant => $accounts) {
		foreach ($accounts as $account_nid => $b) {
			$who = isset($employer_nids[$participant]) ? sirius_node_title($participant) : ($participant == $inv['contact_nid'] ? 'Kept worker' : 'Duplicate');
			$lines[] = '- ' . $who . ' / ' . sirius_worker_merge_account_name($account_nid) . ': ' . sirius_worker_merge_money($b['amt']);
		}
	}

	$lines[] = '';
	$lines[] = 'Still to do by hand:';
	foreach (sirius_worker_merge_after_steps($inv) as $step) { $lines[] = '- ' . $step; }
	return implode("\n", $lines);
}

/**
 * Items grouped by what they are, for people: caches are left out, and the
 * same record type linked through several fields is one row.
 */

function sirius_worker_merge_items_grouped($items) {
	$groups = array();
	foreach ((array) $items as $key => $item) {
		if (!empty($item['cache'])) { continue; }
		if (strpos($key, 'table:sirius_hours_cache') === 0 || strpos($key, 'table:sirius_dispatch_elig_cache') === 0) { continue; }
		$what = !empty($item['what']) ? $item['what'] : $item['label'];
		if (!isset($groups[$what])) { $groups[$what] = array('what' => $what, 'count' => 0, 'via' => array()); }
		$groups[$what]['count'] += $item['count'];
		if (!empty($item['via'])) { $groups[$what]['via'][$item['via']] = TRUE; }
	}
	foreach ($groups as $what => $g) { $groups[$what]['via'] = array_keys($g['via']); }
	uasort($groups, function($a, $b) { return $b['count'] - $a['count']; });
	return array_values($groups);
}

/**
 * How many field references to $nid remain?
 */

function sirius_worker_merge_count_refs($nid) {
	$total = 0;
	foreach (sirius_worker_merge_ref_fields() as $field) {
		$total += db_query("select count(*) from {" . $field['data'] . "} where " . $field['column'] . " = :nid", array(':nid' => $nid))->fetchField();
	}
	return $total;
}

/**
 * We changed field tables directly, so clear the field and entity caches for
 * every entity we touched.
 */

function sirius_worker_merge_clear_caches($touched) {
	foreach ($touched as $entity_type => $ids) {
		$ids = array_keys($ids);
		foreach ($ids as $id) {
			cache_clear_all("field:$entity_type:$id", 'cache_field');
		}
		if (db_table_exists("cache_entity_$entity_type")) {
			foreach ($ids as $id) { cache_clear_all($id, "cache_entity_$entity_type"); }
		}
		entity_get_controller($entity_type)->resetCache($ids);
	}
}


/**
 * Command line.
 *   drush --user=1 php-eval "sirius_worker_merge_cli(KEEP_NID, FROM_NID, 'test');"
 * 'test' prints the inventory. 'live' merges (warnings are allowed, since a
 * person is running it on purpose; they are printed first).
 */

function sirius_worker_merge_cli($worker_nid, $from_worker_nid, $mode = 'test', $note = '') {
	sirius_minilog_echo_active(TRUE);
	$inv = sirius_worker_merge_inventory($worker_nid, $from_worker_nid);
	sirius_minilog("Keep #$worker_nid, merge away #$from_worker_nid");
	foreach (sirius_worker_merge_items_grouped($inv['items']) as $row) { sirius_minilog("WOULD MOVE  $row[count]  $row[what]"); }
	foreach ($inv['notices'] as $msg) { sirius_minilog('NOTE     ' . sirius_worker_merge_msg_plain($msg)); }
	foreach ($inv['warnings'] as $msg) { sirius_minilog('WARNING  ' . sirius_worker_merge_msg_plain($msg), 'warning'); }
	foreach ($inv['errors'] as $msg) { sirius_minilog('BLOCKED  ' . sirius_worker_merge_msg_plain($msg), 'error'); }
	if ($mode != 'live') {
		sirius_minilog('TEST mode: nothing changed.');
		return array('success' => !$inv['errors'], 'msg' => 'Test complete.');
	}
	$result = sirius_worker_merge($worker_nid, $from_worker_nid, array('allow_warnings' => TRUE, 'fingerprint' => $inv['fingerprint'], 'note' => $note));
	sirius_minilog($result['msg']);
	return $result;
}
