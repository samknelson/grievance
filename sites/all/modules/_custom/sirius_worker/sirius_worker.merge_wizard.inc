<?php

/**
 * Worker merge wizard.
 *
 * Steps: Choose workers -> Preview -> Merge -> Results.
 *
 * The wizard lives on a sirius_log node (category worker:merge_wizard, type
 * draft / complete), like the trust election wizard. Start it from the
 * "Merge" tab on the worker being kept (node/%/sirius_worker_merge), or from
 * the "Merge from Above / Below" links in the duplicate ID report.
 *
 * The merge itself is sirius_worker_merge() in sirius_worker.merge.inc.
 */

function sirius_worker_merge_wizard_info() {
	$items = array();
	$items['worker_merge'] = array(
		'name' => 'worker_merge',
		'title' => 'Worker Merge',
		'description' => 'Merge a duplicate worker into the worker being kept.',
		'steps' => array(
			'pair' => array('label' => 'Choose Workers', 'callback' => 'sirius_worker_merge_wizard_pair_form'),
			'preview' => array('label' => 'Preview', 'callback' => 'sirius_worker_merge_wizard_preview_form'),
			'merge' => array('label' => 'Merge', 'callback' => 'sirius_worker_merge_wizard_merge_form'),
			'results' => array('label' => 'Results', 'callback' => 'sirius_worker_merge_wizard_results'),
		),
	);
	return $items;
}

/**
 * Access for the wizard tab on sirius_log nodes: only merge wizard logs.
 */

function sirius_worker_node_tab_merge_wizard_access($wizard_node) {
	if (!user_access('sirius worker merge')) { return FALSE; }
	return $wizard_node->field_sirius_category['und'][0]['value'] == 'worker:merge_wizard';
}

function sirius_worker_node_tab_merge_wizard($wizard_node) {
	return sirius_node_tab_wizard($wizard_node, 'worker_merge');
}

/**
 * Turn what someone typed (a node ID or a Sirius ID) into a worker nid.
 * Returns array($nid, $error).
 */

function sirius_worker_merge_wizard_resolve($input) {
	$input = trim($input);
	if ($input === '') { return array(NULL, t('Enter a worker.')); }
	$domain_nid = sirius_domain_nid();

	// "n123" means node ID 123 and nothing else.
	if (preg_match('/^n(\d+)$/i', $input, $matches)) {
		$node = node_load($matches[1]);
		if (!$node || $node->type != 'sirius_worker') { return array(NULL, t('Node @nid is not a worker.', array('@nid' => $matches[1]))); }
		if ($domain_nid && $node->field_sirius_domain['und'][0]['target_id'] != $domain_nid) {
			return array(NULL, t('Worker #@nid is not in your current domain.', array('@nid' => $node->nid)));
		}
		return array($node->nid, NULL);
	}

	// Candidates: a worker with this node ID, and any workers with this Sirius
	// ID. Sirius IDs are often numbers too, so a number can match both.
	$candidates = array();
	if (preg_match('/^\d+$/', $input)) {
		$node = node_load($input);
		if ($node && $node->type == 'sirius_worker') {
			if ($domain_nid && $node->field_sirius_domain['und'][0]['target_id'] != $domain_nid) {
				return array(NULL, t('Worker #@nid is not in your current domain.', array('@nid' => $input)));
			}
			$candidates[$node->nid] = t('node ID');
		}
	}

	$query = new EntityFieldQuery;
	$query->entityCondition('entity_type', 'node');
	$query->entityCondition('bundle', 'sirius_worker');
	$query->fieldCondition('field_sirius_id', 'value', $input);
	if ($domain_nid) { $query->fieldCondition('field_sirius_domain', 'target_id', $domain_nid); }
	$stmt = $query->execute();
	if ($stmt['node']) {
		foreach (array_keys($stmt['node']) as $nid) {
			if (!isset($candidates[$nid])) { $candidates[$nid] = t('Sirius ID'); }
		}
	}

	if (count($candidates) == 1) { return array(key($candidates), NULL); }
	if (!$candidates) {
		return array(NULL, t('No worker found with node ID or Sirius ID "@id".', array('@id' => $input)));
	}

	// More than one match. Refuse rather than guess: this is exactly the
	// duplicate case.
	$list = array();
	foreach ($candidates as $nid => $how) { $list[] = t('#@nid (@name, matched by @how)', array('@nid' => $nid, '@name' => sirius_node_title($nid), '@how' => $how)); }
	return array(NULL, t('"@id" matches more than one worker: @list. Enter the node ID, and if a node ID and a Sirius ID clash, prefix the node ID with "n", like n@first.', array('@id' => $input, '@list' => implode('; ', $list), '@first' => key($candidates))));
}

/**
 * Start a wizard for a pair and return the wizard node.
 */

function sirius_worker_merge_wizard_create($worker_nid, $from_worker_nid) {
	$wizard_node = sirius_log(
		'worker:merge_wizard',
		'draft',
		"Merge #$from_worker_nid into #$worker_nid",
		'',
		'',
		array($worker_nid, $from_worker_nid),
		NULL,
		array()
	);

	$info = sirius_wizard_info('worker_merge');
	$data = array(
		'worker_nid' => $worker_nid,
		'from_worker_nid' => $from_worker_nid,
		'steps' => array('pair' => array('complete' => TRUE)),
	);
	sirius_wizard_data_set($info, $wizard_node, $data);
	return $wizard_node;
}

function sirius_worker_merge_wizard_is_merged($data) {
	return !empty($data['result']['success']);
}

/**
 * Short description of a worker for the comparison table.
 */

function sirius_worker_merge_wizard_describe($worker_node) {
	$contact_nid = $worker_node->field_sirius_contact['und'][0]['target_id'];

	$statuses = array();
	foreach ((array) $worker_node->field_sirius_member_status['und'] as $tmp) {
		$term = taxonomy_term_load($tmp['tid']);
		if ($term) { $statuses[] = check_plain($term->name); }
	}
	$work_status = '';
	if ($worker_node->field_sirius_work_status['und'][0]['tid']) {
		$term = taxonomy_term_load($worker_node->field_sirius_work_status['und'][0]['tid']);
		if ($term) { $work_status = check_plain($term->name); }
	}
	$employer = '';
	if ($worker_node->field_grievance_shop['und'][0]['target_id']) {
		$employer = check_plain(sirius_node_title($worker_node->field_grievance_shop['und'][0]['target_id']));
	}
	$user = sirius_worker_get_user($worker_node->nid);

	return array(
		'name' => l($worker_node->title, 'node/' . $worker_node->nid, array('attributes' => array('target' => '_blank'))),
		'nid' => $worker_node->nid,
		'sirius_id' => check_plain($worker_node->field_sirius_id['und'][0]['value']),
		// Unmasked on purpose: admins need the full SSN to tell whether two
		// records are the same person. Odd values are shown as stored.
		'ssn' => check_plain(sirius_ssn_format($worker_node->field_sirius_ssn['und'][0]['value']) ?: $worker_node->field_sirius_ssn['und'][0]['value']),
		'dob' => check_plain(substr($worker_node->field_sirius_dob['und'][0]['value'], 0, 10)),
		'email' => check_plain($worker_node->field_sirius_email['und'][0]['value']),
		'phone' => check_plain($worker_node->field_sirius_phone['und'][0]['value']),
		'member_status' => implode(', ', $statuses),
		'work_status' => $work_status,
		'employer' => $employer,
		'login' => $user ? check_plain($user->name) . ($user->status ? '' : ' (blocked)') : t('none'),
		'contact' => $contact_nid ? l("#$contact_nid", "node/$contact_nid", array('attributes' => array('target' => '_blank'))) : t('none'),
		'created' => date('Y-m-d', $worker_node->created),
	);
}

function sirius_worker_merge_wizard_comparison($worker_nid, $from_worker_nid) {
	$keep = node_load($worker_nid);
	$from = node_load($from_worker_nid);
	if (!$keep || !$from || $keep->type != 'sirius_worker' || $from->type != 'sirius_worker') { return ''; }

	$a = sirius_worker_merge_wizard_describe($keep);
	$b = sirius_worker_merge_wizard_describe($from);
	$labels = array(
		'name' => t('Name'),
		'nid' => t('Node ID'),
		'sirius_id' => t('Sirius ID'),
		'ssn' => t('SSN'),
		'dob' => t('Date of birth'),
		'email' => t('Email'),
		'phone' => t('Phone'),
		'member_status' => t('Member status'),
		'work_status' => t('Work status'),
		'employer' => t('Employer'),
		'login' => t('Login'),
		'contact' => t('Contact record'),
		'created' => t('Created'),
	);
	$rows = array();
	foreach ($labels as $key => $label) {
		$row = array($label, $a[$key], $b[$key]);
		if (strip_tags($a[$key]) != strip_tags($b[$key]) && !in_array($key, array('name', 'nid', 'contact', 'created'))) {
			$rows[] = array('data' => $row, 'class' => array('sirius_worker_merge_differs'));
		} else {
			$rows[] = $row;
		}
	}

	$html = '<p>' . t('The worker on the left is kept, and its own details stay as they are. Everything linked to the worker on the right moves to the left, and then the worker on the right is deleted. Details that differ are in bold.') . '</p>';
	$html .= theme('table', array(
		'header' => array('', t('KEEP'), t('DUPLICATE (will be deleted)')),
		'rows' => $rows,
	));
	return $html;
}

/************************************************************************************************
 * Step 1: Choose workers
 ************************************************************************************************/

function sirius_worker_merge_wizard_pair_form($form, &$form_state, $info, $data, $wizard_node, $current_step) {
	$form_state['info'] = $info;
	$form_state['wizard_nid'] = $wizard_node->nid;
	$form_state['current_step'] = $current_step;

	if (sirius_worker_merge_wizard_is_merged($data)) {
		$form['done'] = array('#markup' => '<p>' . t('This merge has already been done. Start a new merge from the worker\'s Merge tab.') . '</p>');
		return $form;
	}

	$form['intro'] = array(
		'#markup' => '<p>' . t('Choose the worker to keep and the duplicate worker to merge into it. You can enter a node ID or a Sirius ID (or n plus the node ID, like n12345, to mean the node ID only). Nothing changes until the Merge step.') . '</p>',
	);

	$form['worker'] = array(
		'#type' => 'textfield',
		'#title' => t('Worker to KEEP'),
		'#size' => 12,
		'#required' => TRUE,
		'#default_value' => $data['worker_nid'],
	);

	$form['from_worker'] = array(
		'#type' => 'textfield',
		'#title' => t('Duplicate worker to MERGE AWAY (will be deleted)'),
		'#size' => 12,
		'#required' => TRUE,
		'#default_value' => $data['from_worker_nid'],
	);

	$form['submit'] = array(
		'#type' => 'submit',
		'#value' => t('Next: Preview'),
	);

	return $form;
}

function sirius_worker_merge_wizard_pair_form_validate($form, &$form_state) {
	if (empty($form_state['values']['worker'])) { return; }
	list($nid, $error) = sirius_worker_merge_wizard_resolve($form_state['values']['worker']);
	if ($error) { form_set_error('worker', $error); }
	$form_state['worker_nid'] = $nid;

	list($from_nid, $error) = sirius_worker_merge_wizard_resolve($form_state['values']['from_worker']);
	if ($error) { form_set_error('from_worker', $error); }
	$form_state['from_worker_nid'] = $from_nid;

	if ($nid && $from_nid && $nid == $from_nid) {
		form_set_error('from_worker', t('The two workers are the same.'));
	}
}

function sirius_worker_merge_wizard_pair_form_submit($form, &$form_state) {
	$info = $form_state['info'];
	$wizard_node = node_load($form_state['wizard_nid'], NULL, TRUE);
	$data = sirius_wizard_data($info, $wizard_node);
	if (sirius_worker_merge_wizard_is_merged($data)) { return; }

	$data['worker_nid'] = $form_state['worker_nid'];
	$data['from_worker_nid'] = $form_state['from_worker_nid'];
	unset($data['fingerprint']);
	unset($data['warnings_ack']);

	$wizard_node->field_sirius_message['und'][0]['value'] = "Merge #$data[from_worker_nid] into #$data[worker_nid]";
	sirius_wizard_submit($info, $data, $wizard_node, $form_state['current_step'], t('Workers chosen.'));
}

/************************************************************************************************
 * Step 2: Preview
 ************************************************************************************************/

function sirius_worker_merge_wizard_preview_form($form, &$form_state, $info, $data, $wizard_node, $current_step) {
	$form_state['info'] = $info;
	$form_state['wizard_nid'] = $wizard_node->nid;
	$form_state['current_step'] = $current_step;

	if (sirius_worker_merge_wizard_is_merged($data)) {
		$form['done'] = array('#markup' => '<p>' . t('This merge has already been done. See the Results step.') . '</p>');
		return $form;
	}

	$inv = sirius_worker_merge_inventory($data['worker_nid'], $data['from_worker_nid']);
	$form_state['has_warnings'] = !empty($inv['warnings']);

	// What the person was looking at. If the records change before they
	// click, validation catches it and shows the new preview.
	$form['fingerprint'] = array('#type' => 'hidden', '#value' => $inv['fingerprint']);

	$inv['comparison_html'] = '<h2 class="smw-section">' . t('The two records') . '</h2>' . sirius_worker_merge_wizard_comparison($data['worker_nid'], $data['from_worker_nid']);
	$html = sirius_worker_merge_wizard_render_inventory($inv);
	$form['preview'] = array('#markup' => $html);

	if ($inv['errors']) {
		$form['blocked'] = array(
			'#markup' => '<p><strong>' . t('This merge can\'t go ahead until the items under "Fix before merging" are fixed. Fix them, then reload this page.') . '</strong></p>',
		);
		return $form;
	}

	if ($inv['warnings']) {
		$form['warnings_ack'] = array(
			'#type' => 'checkbox',
			'#title' => t('I have reviewed the warnings above and still want to merge.'),
			'#required' => TRUE,
		);
	}

	$form['submit'] = array(
		'#type' => 'submit',
		'#value' => t('Next: Merge'),
	);

	return $form;
}

function sirius_worker_merge_wizard_preview_form_validate($form, &$form_state) {
	$wizard_node = node_load($form_state['wizard_nid'], NULL, TRUE);
	$data = sirius_wizard_data($form_state['info'], $wizard_node);
	$inv = sirius_worker_merge_inventory($data['worker_nid'], $data['from_worker_nid']);
	if ($inv['fingerprint'] != $form_state['input']['fingerprint']) {
		form_set_error('', t('The records changed while you were looking at the preview. Review the updated preview below.'));
	}
	$form_state['fingerprint'] = $inv['fingerprint'];
}

function sirius_worker_merge_wizard_preview_form_submit($form, &$form_state) {
	$info = $form_state['info'];
	$wizard_node = node_load($form_state['wizard_nid'], NULL, TRUE);
	$data = sirius_wizard_data($info, $wizard_node);
	if (sirius_worker_merge_wizard_is_merged($data)) { return; }

	$data['fingerprint'] = $form_state['fingerprint'];
	$data['warnings_ack'] = $form_state['has_warnings'] ? (bool) $form_state['values']['warnings_ack'] : FALSE;
	sirius_wizard_submit($info, $data, $wizard_node, $form_state['current_step'], t('Preview reviewed.'));
}

/************************************************************************************************
 * Rendering helpers (shared by Preview and Results)
 ************************************************************************************************/

function sirius_worker_merge_wizard_css() {
	return '<style>
.smw-banner { padding: 12px 16px; margin: 0 0 16px; border-radius: 4px; font-size: 1.1em; border: 1px solid; }
.smw-banner strong { display: block; font-size: 1.15em; margin-bottom: 2px; }
.smw-banner-ok { background: #edf7ed; border-color: #8bc48a; color: #1e4620; }
.smw-banner-warn { background: #fff8e5; border-color: #e6c35c; color: #5c4400; }
.smw-banner-error { background: #fdecea; border-color: #e59a94; color: #611a15; }
.smw-card { border: 1px solid #ddd; border-left-width: 5px; border-radius: 4px; padding: 10px 14px; margin: 0 0 12px; background: #fff; }
.smw-card-error { border-left-color: #d9534f; }
.smw-card-warning { border-left-color: #e0a800; }
.smw-card-notice { border-left-color: #5b9bd5; }
.smw-card-title { font-weight: bold; font-size: 1.05em; margin-bottom: 4px; }
.smw-card p { margin: 4px 0; }
.smw-card table { margin: 8px 0 4px; }
.smw-todo { background: #f6f6f6; padding: 6px 10px; border-radius: 3px; }
.smw-section { margin: 24px 0 8px; }
.smw-facts th { text-align: left; width: 180px; vertical-align: top; }
.smw-num { text-align: right; white-space: nowrap; }
.smw-zero { color: #1e7b34; font-weight: bold; }
.smw-nonzero { color: #b52b27; font-weight: bold; }
.smw-muted { color: #777; font-size: 0.92em; }
.sirius_worker_merge_differs td { font-weight: bold; }
details.smw-tech { margin-top: 24px; }
details.smw-tech summary { cursor: pointer; color: #555; }
</style>';
}

function sirius_worker_merge_wizard_cell($cell) {
	if (is_array($cell)) {
		if (!empty($cell['nid'])) { return l($cell['text'], 'node/' . $cell['nid'], array('attributes' => array('target' => '_blank'))); }
		if (isset($cell['html'])) { return $cell['html']; }
		return check_plain($cell['text']);
	}
	return check_plain($cell);
}

function sirius_worker_merge_wizard_table($header, $rows, $attributes = array()) {
	$out_rows = array();
	foreach ($rows as $row) {
		$out = array();
		foreach ($row as $cell) {
			if (is_array($cell) && isset($cell['class'])) {
				$out[] = array('data' => sirius_worker_merge_wizard_cell($cell), 'class' => $cell['class']);
			} else {
				$out[] = sirius_worker_merge_wizard_cell($cell);
			}
		}
		$out_rows[] = $out;
	}
	$out_header = array();
	foreach ($header as $h) {
		$out_header[] = is_array($h) ? array('data' => check_plain($h['text']), 'class' => $h['class']) : check_plain($h);
	}
	return theme('table', array('header' => $out_header, 'rows' => $out_rows, 'attributes' => $attributes));
}

function sirius_worker_merge_wizard_render_msg($msg, $level) {
	$msg = sirius_worker_merge_msg_norm($msg);
	$html = '<div class="smw-card smw-card-' . $level . '">';
	if ($msg['title']) { $html .= '<div class="smw-card-title">' . check_plain($msg['title']) . '</div>'; }
	$html .= '<p>' . check_plain($msg['text']) . '</p>';
	if (!empty($msg['table']['rows'])) {
		$html .= sirius_worker_merge_wizard_table($msg['table']['header'], $msg['table']['rows']);
	}
	if (!empty($msg['todo'])) {
		$html .= '<p class="smw-todo"><strong>' . t('What to do:') . '</strong> ' . check_plain($msg['todo']) . '</p>';
	}
	$html .= '</div>';
	return $html;
}

function sirius_worker_merge_wizard_render_msgs($msgs, $level) {
	$html = '';
	foreach ((array) $msgs as $msg) { $html .= sirius_worker_merge_wizard_render_msg($msg, $level); }
	return $html;
}

function sirius_worker_merge_wizard_render_moved($items, $empty_text) {
	$groups = sirius_worker_merge_items_grouped($items);
	if (!$groups) { return '<p>' . check_plain($empty_text) . '</p>'; }
	$rows = array();
	$total = 0;
	foreach ($groups as $g) {
		$rows[] = array($g['what'], array('text' => number_format($g['count']), 'class' => array('smw-num')), array('html' => '<span class="smw-muted">' . check_plain(implode(', ', $g['via'])) . '</span>'));
		$total += $g['count'];
	}
	$rows[] = array(array('html' => '<strong>' . t('Total') . '</strong>'), array('html' => '<strong>' . number_format($total) . '</strong>', 'class' => array('smw-num')), '');
	return sirius_worker_merge_wizard_table(array(t('Record type'), array('text' => t('How many'), 'class' => array('smw-num')), t('Linked through')), $rows);
}

function sirius_worker_merge_wizard_money_cell($amt) {
	return array('text' => sirius_worker_merge_money($amt), 'class' => array('smw-num'));
}

function sirius_worker_merge_wizard_change_cell($amt) {
	$amt = round((float) $amt, 2);
	$class = ($amt == 0) ? 'smw-zero' : 'smw-nonzero';
	$text = ($amt == 0) ? t('No change') : sirius_worker_merge_money($amt);
	return array('html' => '<span class="' . $class . '">' . check_plain($text) . '</span>', 'class' => array('smw-num'));
}

/**
 * Before / after balance tables for the Results screen.
 */

function sirius_worker_merge_wizard_render_balances($balances, $kept_name, $removed_name) {
	if (!$balances) {
		return '<p>' . t('Ledger balances were not checked for this merge.') . '</p>';
	}
	$html = '';
	if (empty($balances['changed'])) {
		$html .= '<div class="smw-banner smw-banner-ok"><strong>' . t('No charges were added.') . '</strong>' . t('Every balance below was checked right before and right after the merge, inside the same database transaction, and none of them changed. If any had changed, the whole merge would have been undone automatically.') . '</div>';
	} else {
		$html .= '<div class="smw-banner smw-banner-error"><strong>' . t('A balance changed.') . '</strong>' . t('This should not happen. Contact support.') . '</div>';
	}

	$html .= '<h3>' . t('Employer balances') . '</h3>';
	if (!$balances['employers']) {
		$html .= '<p class="smw-muted">' . t('The employers these workers have pay periods with have no ledger entries.') . '</p>';
	} else {
		$rows = array();
		foreach ($balances['employers'] as $r) {
			$rows[] = array(sirius_worker_merge_link_cell($r['employer'], $r['employer_nid']), $r['account'], sirius_worker_merge_wizard_money_cell($r['before']), sirius_worker_merge_wizard_money_cell($r['after']), sirius_worker_merge_wizard_change_cell($r['after'] - $r['before']));
		}
		$num = array('smw-num');
		$html .= sirius_worker_merge_wizard_table(array(t('Employer'), t('Account'), array('text' => t('Before'), 'class' => $num), array('text' => t('After'), 'class' => $num), array('text' => t('Change'), 'class' => $num)), $rows);
	}

	$html .= '<h3>' . t('Worker balance') . '</h3>';
	if (!$balances['worker']) {
		$html .= '<p class="smw-muted">' . t('Neither worker had any ledger entries.') . '</p>';
	} else {
		$rows = array();
		foreach ($balances['worker'] as $r) {
			$before = $r['keep_before'] + $r['from_before'];
			$rows[] = array($r['account'], sirius_worker_merge_wizard_money_cell($r['keep_before']), sirius_worker_merge_wizard_money_cell($r['from_before']), sirius_worker_merge_wizard_money_cell($r['after']), sirius_worker_merge_wizard_change_cell($r['after'] - $before));
		}
		$num = array('smw-num');
		$html .= '<p class="smw-muted">' . t('The duplicate\'s ledger entries now belong to the kept worker, so "After" should equal the two "Before" amounts added together.') . '</p>';
		$html .= sirius_worker_merge_wizard_table(array(t('Account'), array('text' => t('@name before', array('@name' => $kept_name)), 'class' => $num), array('text' => t('@name before', array('@name' => $removed_name)), 'class' => $num), array('text' => t('@name after', array('@name' => $kept_name)), 'class' => $num), array('text' => t('Change'), 'class' => $num)), $rows);
	}
	return $html;
}

/**
 * Current balances for the Preview screen.
 */

function sirius_worker_merge_wizard_render_balances_now($inv) {
	if (!db_table_exists('sirius_ledger_ar')) { return ''; }
	$now = sirius_worker_merge_balances(array_merge(array_filter(array($inv['contact_nid'], $inv['from_contact_nid'])), (array) $inv['employer_nids']));
	$report = sirius_worker_merge_balance_report($now, array(), $inv['contact_nid'], $inv['from_contact_nid'], (array) $inv['employer_nids']);
	$rows = array();
	foreach ($report['employers'] as $r) {
		$rows[] = array(sirius_worker_merge_link_cell($r['employer'], $r['employer_nid']), $r['account'], sirius_worker_merge_wizard_money_cell($r['before']));
	}
	foreach ($report['worker'] as $r) {
		$rows[] = array(t('Kept worker'), $r['account'], sirius_worker_merge_wizard_money_cell($r['keep_before']));
		if ($inv['from_contact_nid']) { $rows[] = array(t('Duplicate'), $r['account'], sirius_worker_merge_wizard_money_cell($r['from_before'])); }
	}
	$html = '<h2 class="smw-section">' . t('Balances right now') . '</h2>';
	$html .= '<p>' . t('The merge never creates charges. These balances are checked again right before and after the merge, and if any of them changes, the whole merge is undone. The Results screen shows before and after.') . '</p>';
	if (!$rows) {
		$html .= '<p class="smw-muted">' . t('Neither worker, nor the employers they have pay periods with, has any ledger entries.') . '</p>';
	} else {
		$html .= sirius_worker_merge_wizard_table(array(t('Whose balance'), t('Account'), array('text' => t('Balance'), 'class' => array('smw-num'))), $rows);
	}
	return $html;
}

/************************************************************************************************
 * Preview body
 ************************************************************************************************/

function sirius_worker_merge_wizard_render_inventory($inv) {
	$html = sirius_worker_merge_wizard_css();
	$kept_name = $inv['worker_nid'] ? sirius_node_title($inv['worker_nid']) : '';
	$n_err = count($inv['errors']);
	$n_warn = count($inv['warnings']);

	if ($n_err) {
		$html .= '<div class="smw-banner smw-banner-error"><strong>' . format_plural($n_err, 'Can\'t merge yet: 1 thing to fix first', 'Can\'t merge yet: @count things to fix first') . '</strong>' . t('Fix the items in red below, then reload this page.') . '</div>';
	} else if ($n_warn) {
		$html .= '<div class="smw-banner smw-banner-warn"><strong>' . format_plural($n_warn, 'Ready to merge after you review 1 warning', 'Ready to merge after you review @count warnings') . '</strong>' . t('Read the items in yellow below. If you\'re sure, tick the box at the bottom to continue.') . '</div>';
	} else {
		$html .= '<div class="smw-banner smw-banner-ok"><strong>' . t('Ready to merge') . '</strong>' . t('No problems found.') . '</div>';
	}

	$html .= $inv['comparison_html'];

	if ($n_err) {
		$html .= '<h2 class="smw-section">' . t('Fix before merging') . '</h2>';
		$html .= sirius_worker_merge_wizard_render_msgs($inv['errors'], 'error');
	}
	if ($n_warn) {
		$html .= '<h2 class="smw-section">' . t('Please review') . '</h2>';
		$html .= sirius_worker_merge_wizard_render_msgs($inv['warnings'], 'warning');
	}
	if ($inv['notices']) {
		$html .= '<h2 class="smw-section">' . t('What else will happen') . '</h2>';
		$html .= '<p class="smw-muted">' . t('Nothing to do here. These are handled automatically.') . '</p>';
		$html .= sirius_worker_merge_wizard_render_msgs($inv['notices'], 'notice');
	}

	if (!$n_err || $inv['items']) {
		$html .= '<h2 class="smw-section">' . t('What moves to @name', array('@name' => $kept_name)) . '</h2>';
		$html .= sirius_worker_merge_wizard_render_moved($inv['items'], t('Nothing is linked to the duplicate, so only the duplicate record itself will be deleted.'));
		$html .= sirius_worker_merge_wizard_render_balances_now($inv);
	}

	$html .= '<p class="smw-muted">' . t('Not covered: worker IDs written inside free text (for example in notes) or in outside systems. A full copy of the duplicate\'s records is saved in a log entry on the kept worker, but there is no automatic undo.') . '</p>';
	return $html;
}

/************************************************************************************************
 * Step 3: Merge
 ************************************************************************************************/

function sirius_worker_merge_wizard_merge_form($form, &$form_state, $info, $data, $wizard_node, $current_step) {
	$form_state['info'] = $info;
	$form_state['wizard_nid'] = $wizard_node->nid;
	$form_state['current_step'] = $current_step;

	if (sirius_worker_merge_wizard_is_merged($data)) {
		$form['done'] = array('#markup' => '<p>' . t('This merge has already been done. See the Results step.') . '</p>');
		return $form;
	}

	$keep = node_load($data['worker_nid']);
	$from = node_load($data['from_worker_nid']);
	if (!$keep || !$from) {
		$form['missing'] = array('#markup' => '<p>' . t('One of the workers no longer exists. Go back to Choose Workers.') . '</p>');
		return $form;
	}

	if (!empty($data['result']) && empty($data['result']['success'])) {
		$form['last'] = array(
			'#markup' => '<div class="messages error">' . t('The last attempt failed and nothing was changed: @msg', array('@msg' => $data['result']['msg'])) . '</div><details><summary>' . t('Technical log') . '</summary>' . $data['result']['log_html'] . '</details>',
		);
	}

	$form['intro'] = array(
		'#markup' => '<p>' . t('You are about to merge <strong>@from</strong> (#@from_nid) into <strong>@keep</strong> (#@keep_nid). @from will be deleted. This cannot be undone.', array(
			'@from' => $from->title, '@from_nid' => $from->nid,
			'@keep' => $keep->title, '@keep_nid' => $keep->nid,
		)) . '</p>',
	);

	$form['note'] = array(
		'#type' => 'textarea',
		'#title' => t('Note for the kept worker\'s log'),
		'#description' => t('Why these are the same person, and anything else worth recording. It goes into a log note on the kept worker, along with what moved and what is still to do by hand.'),
		'#required' => TRUE,
		'#rows' => 3,
	);

	$form['confirm_nid'] = array(
		'#type' => 'textfield',
		'#title' => t('To confirm, type the node ID of the worker being deleted (@nid)', array('@nid' => $from->nid)),
		'#size' => 12,
		'#required' => TRUE,
	);

	$form['submit'] = array(
		'#type' => 'submit',
		'#value' => t('Merge now'),
	);

	return $form;
}

function sirius_worker_merge_wizard_merge_form_validate($form, &$form_state) {
	$wizard_node = node_load($form_state['wizard_nid'], NULL, TRUE);
	$data = sirius_wizard_data($form_state['info'], $wizard_node);
	if (trim($form_state['values']['confirm_nid']) != $data['from_worker_nid']) {
		form_set_error('confirm_nid', t('That is not the node ID of the worker being deleted.'));
	}
}

function sirius_worker_merge_wizard_merge_form_submit($form, &$form_state) {
	$info = $form_state['info'];
	$wizard_nid = $form_state['wizard_nid'];
	$wizard_node = node_load($wizard_nid, NULL, TRUE);
	$data = sirius_wizard_data($info, $wizard_node);
	if (sirius_worker_merge_wizard_is_merged($data)) { return; }

	$after_steps = sirius_worker_merge_after_steps(sirius_worker_merge_inventory($data['worker_nid'], $data['from_worker_nid']));

	sirius_minilog_reset();
	$result = sirius_worker_merge($data['worker_nid'], $data['from_worker_nid'], array(
		'fingerprint' => $data['fingerprint'],
		'allow_warnings' => !empty($data['warnings_ack']),
		'note' => trim($form_state['values']['note']),
	));
	$result['log_html'] = sirius_minilog_render_html();
	$result['ts'] = time();
	global $user;
	$result['uid'] = $user->uid;

	// The merge re-points this log node's handler fields in the database, so
	// reload it before saving, or we would write the old worker back.
	$wizard_node = node_load($wizard_nid, NULL, TRUE);
	$data = sirius_wizard_data($info, $wizard_node);
	$data['result'] = $result;
	if ($result['success']) { $data['after_steps'] = $after_steps; }

	if ($result['success']) {
		$wizard_node->field_sirius_type['und'][0]['value'] = 'complete';
		sirius_wizard_submit($info, $data, $wizard_node, $form_state['current_step'], t('Workers merged.'));
		return;
	}

	// Records changed since the preview: send them back to it.
	if (!empty($data['fingerprint'])) {
		$inv = sirius_worker_merge_inventory($data['worker_nid'], $data['from_worker_nid']);
		if ($inv['fingerprint'] != $data['fingerprint']) {
			$data['steps']['preview']['complete'] = FALSE;
			unset($data['fingerprint']);
		}
	}
	sirius_wizard_submit($info, $data, $wizard_node, $form_state['current_step'], t('The merge did not run.'), array('incomplete' => TRUE));
	drupal_set_message(check_plain($result['msg']), 'error');
}

/************************************************************************************************
 * Step 4: Results
 ************************************************************************************************/

function sirius_worker_merge_wizard_results($info, $data, $wizard_node, $current_step) {
	$result = $data['result'];
	if (!$result) {
		return array('#markup' => '<p>' . t('The merge has not been run yet.') . '</p>');
	}

	$html = sirius_worker_merge_wizard_css();

	if (!$result['success']) {
		$html .= '<div class="smw-banner smw-banner-error"><strong>' . t('The merge did not happen. Nothing was changed.') . '</strong>' . check_plain($result['msg']) . '</div>';
		$html .= '<p>' . t('Go back to the Preview step to see what needs attention.') . '</p>';
		$html .= '<details class="smw-tech"><summary>' . t('Technical log') . '</summary>' . $result['log_html'] . '</details>';
		return array('#markup' => $html);
	}

	$r = $result['report'];
	if (!$r) {
		// Merges done before the readable report existed.
		$html .= '<div class="smw-banner smw-banner-ok"><strong>' . t('Merge complete') . '</strong>' . t('Worker #@from was merged into !keep on @date.', array(
			'@from' => $data['from_worker_nid'],
			'!keep' => l(sirius_node_title($data['worker_nid']), 'node/' . $data['worker_nid']),
			'@date' => date('M j, Y g:i A', $result['ts']),
		)) . '</div>';
		if (!empty($data['after_steps'])) {
			$html .= '<h2 class="smw-section">' . t('Still to do by hand') . '</h2>';
			$html .= '<ul><li>' . implode('</li><li>', array_map('check_plain', $data['after_steps'])) . '</li></ul>';
		}
		$html .= '<details class="smw-tech"><summary>' . t('Technical log') . '</summary>' . $result['log_html'] . '</details>';
		return array('#markup' => $html);
	}

	$kept_link = l($r['kept']['name'], 'node/' . $r['kept']['nid']);
	$kept_name = $r['kept']['name'];
	$removed_name = $r['removed']['name'];

	// //////////////////////////////////////////////////
	// Headline
	// //////////////////////////////////////////////////

	$html .= '<div class="smw-banner smw-banner-ok"><strong>' . t('Merge complete') . '</strong>'
		. t('@removed was merged into !kept. The duplicate record has been deleted and everything linked to it now belongs to @kept_name.', array(
			'@removed' => $removed_name, '!kept' => $kept_link, '@kept_name' => $kept_name,
		)) . '</div>';

	$facts = array();
	$facts[] = array(t('Kept worker'), array('html' => $kept_link . ' <span class="smw-muted">' . check_plain(t('Sirius ID @id, node #@nid', array('@id' => $r['kept']['sirius_id'] ?: t('none'), '@nid' => $r['kept']['nid']))) . '</span>'));
	$facts[] = array(t('Deleted duplicate'), array('html' => check_plain($removed_name) . ' <span class="smw-muted">' . check_plain(t('Sirius ID @id, node #@nid', array('@id' => $r['removed']['sirius_id'] ?: t('none'), '@nid' => $r['removed']['nid']))) . '</span>'));
	$facts[] = array(t('Merged by'), t('@name on @date', array('@name' => $r['by'], '@date' => date('M j, Y \a\t g:i A', $r['ts']))));
	if ($r['note']) { $facts[] = array(t('Reason'), $r['note']); }
	$facts[] = array(t('Log entries'), t('A detailed merge note, and a public comment (@ct) signed by @user, were added to @name\'s log.', array('@name' => $kept_name, '@user' => $r['by'], '@ct' => !empty($r['quicklog']) ? $r['quicklog'] : 'Comment / Public')));
	$rows = array();
	foreach ($facts as $f) { $rows[] = array(array('html' => '<strong>' . check_plain($f[0]) . '</strong>'), $f[1]); }
	$html .= sirius_worker_merge_wizard_table(array(), $rows, array('class' => array('smw-facts')));

	// //////////////////////////////////////////////////
	// Charges
	// //////////////////////////////////////////////////

	$html .= '<h2 class="smw-section">' . t('Charges check') . '</h2>';
	$html .= sirius_worker_merge_wizard_render_balances($r['balances'], $kept_name, $removed_name);

	// //////////////////////////////////////////////////
	// What moved
	// //////////////////////////////////////////////////

	$html .= '<h2 class="smw-section">' . t('What moved to @name', array('@name' => $kept_name)) . '</h2>';
	$html .= sirius_worker_merge_wizard_render_moved($r['items'], t('Nothing was linked to the duplicate, so only the duplicate record itself was deleted.'));

	// //////////////////////////////////////////////////
	// Duplicates removed
	// //////////////////////////////////////////////////

	if ($r['payperiod_drops'] || $r['wym_months']) {
		$html .= '<h2 class="smw-section">' . t('Duplicate records removed') . '</h2>';
		$html .= '<p class="smw-muted">' . t('These were copies the two workers both had. Full copies are saved in the log entry, and no hours were lost.') . '</p>';
		if ($r['payperiod_drops']) {
			$rows = array();
			foreach ($r['payperiod_drops'] as $pp_nid => $pp) {
				$rows[] = array($pp['month'], $pp['employer'], sirius_worker_merge_hours($pp['keep_hours']), sirius_worker_merge_hours($pp['from_hours']), $pp['result']);
			}
			$html .= '<h3>' . format_plural(count($rows), '1 pay period', '@count pay periods') . '</h3>';
			$html .= sirius_worker_merge_wizard_table(array(t('Month'), t('Employer'), t('@name\'s hours', array('@name' => $kept_name)), t('@name\'s hours', array('@name' => $removed_name)), t('What happened')), $rows);
		}
		if ($r['wym_months']) {
			$html .= '<h3>' . format_plural(count($r['wym_months']), '1 SMF worker month', '@count SMF worker months') . '</h3>';
			$html .= '<p>' . t('@name already had an SMF worker month for @months, so the duplicate\'s copies were removed.', array('@name' => $kept_name, '@months' => sirius_worker_merge_ym_ranges($r['wym_months']))) . '</p>';
		}
	}

	// //////////////////////////////////////////////////
	// Other changes
	// //////////////////////////////////////////////////

	$other = array();
	if ($r['login_disabled']) { $other[] = t('The duplicate\'s login (@name) was turned off.', array('@name' => $r['login_disabled'])); }
	if ($r['removed']['contact_nid']) {
		$other[] = $r['removed']['contact_deleted']
			? t('The duplicate\'s contact record was deleted.')
			: t('The duplicate\'s contact record (#@nid) was kept because something else still uses it.', array('@nid' => $r['removed']['contact_nid']));
	}
	if ($r['removed']['sirius_id'] && $r['removed']['sirius_id'] != $r['kept']['sirius_id']) {
		$other[] = t('Sirius ID @id no longer exists. @name keeps Sirius ID @keep.', array('@id' => $r['removed']['sirius_id'], '@name' => $kept_name, '@keep' => $r['kept']['sirius_id'] ?: t('none')));
	}
	foreach ((array) $r['edls_left'] as $label => $n) {
		$other[] = t('@label left on the old ID: @n, because @name already had one on the same day. Fix these by hand.', array('@n' => $n, '@label' => $label, '@name' => $kept_name));
	}
	if ($other) {
		$html .= '<h2 class="smw-section">' . t('Other changes') . '</h2>';
		$html .= '<ul><li>' . implode('</li><li>', array_map('check_plain', $other)) . '</li></ul>';
	}

	if ($r['warnings']) {
		$html .= '<h2 class="smw-section">' . t('Warnings you reviewed before merging') . '</h2>';
		$html .= sirius_worker_merge_wizard_render_msgs($r['warnings'], 'warning');
	}

	// //////////////////////////////////////////////////
	// Still to do
	// //////////////////////////////////////////////////

	if (!empty($r['after_steps'])) {
		$html .= '<h2 class="smw-section">' . t('Still to do by hand') . '</h2>';
		$html .= '<ul><li>' . implode('</li><li>', array_map('check_plain', $r['after_steps'])) . '</li></ul>';
	}

	$html .= '<details class="smw-tech"><summary>' . t('Technical log (for support)') . '</summary>' . $result['log_html'] . '</details>';
	return array('#markup' => $html);
}

/************************************************************************************************
 * "Merge" tab on the worker: start a wizard with this worker as the one to keep.
 ************************************************************************************************/

function sirius_node_tab_worker_merge_access($worker_node) {
	return user_access('sirius worker merge');
}

function sirius_node_tab_worker_merge($worker_node) {
	return drupal_get_form('sirius_node_tab_worker_merge_form', $worker_node);
}

function sirius_node_tab_worker_merge_form($form, &$form_state, $worker_node) {
	$form_state['worker_nid'] = $worker_node->nid;

	$form['intro'] = array(
		'#markup' => '<p>' . t('Merge a duplicate worker into <strong>@name</strong>. The next screens show you everything that will move, and anything that needs fixing first, before anything changes.', array('@name' => $worker_node->title)) . '</p>',
	);

	$form['from_worker'] = array(
		'#type' => 'textfield',
		'#size' => 12,
		'#title' => t('Duplicate worker to merge away (node ID or Sirius ID)'),
		'#required' => TRUE,
		'#default_value' => isset($_GET['from_worker_nid']) ? check_plain($_GET['from_worker_nid']) : '',
	);

	$form['submit'] = array(
		'#type' => 'submit',
		'#value' => t('Start'),
	);

	// Earlier merge wizards for this worker.
	$query = new EntityFieldQuery;
	$query->entityCondition('entity_type', 'node');
	$query->entityCondition('bundle', 'sirius_log');
	$query->fieldCondition('field_sirius_category', 'value', 'worker:merge_wizard');
	$query->fieldCondition('field_sirius_log_handler', 'target_id', $worker_node->nid);
	$query->propertyOrderBy('nid', 'desc');
	$query->range(0, 20);
	$stmt = $query->execute();
	if ($stmt['node']) {
		$rows = array();
		foreach (node_load_multiple(array_keys($stmt['node'])) as $log_node) {
			$rows[] = array(
				date('Y-m-d H:i', $log_node->created),
				check_plain($log_node->field_sirius_message['und'][0]['value']),
				check_plain($log_node->field_sirius_type['und'][0]['value']),
				l(t('Open'), 'node/' . $log_node->nid . '/sirius_worker_merge_wizard', array('attributes' => array('class' => array('tool-button')))),
			);
		}
		$form['history'] = array(
			'#markup' => '<h2>' . t('Earlier merges') . '</h2>' . theme('table', array('header' => array(t('Started'), t('Merge'), t('Status'), ''), 'rows' => $rows)),
			'#weight' => 100,
		);
	}

	return $form;
}

function sirius_node_tab_worker_merge_form_validate($form, &$form_state) {
	list($from_nid, $error) = sirius_worker_merge_wizard_resolve($form_state['values']['from_worker']);
	if ($error) { form_set_error('from_worker', $error); return; }
	if ($from_nid == $form_state['worker_nid']) { form_set_error('from_worker', t('That is this worker.')); return; }
	$form_state['from_worker_nid'] = $from_nid;
}

function sirius_node_tab_worker_merge_form_submit($form, &$form_state) {
	$wizard_node = sirius_worker_merge_wizard_create($form_state['worker_nid'], $form_state['from_worker_nid']);
	drupal_goto('node/' . $wizard_node->nid . '/sirius_worker_merge_wizard');
}
