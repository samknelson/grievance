<?php

sirius_require('sirius_smf', 'sirius_smf.assessment.inc');

///////////////////////////////////////
// Run for all employers
///////////////////////////////////////

function sirius_smf_page_assessment() {
	return drupal_get_form('sirius_smf_page_assessment_form');
}

function sirius_smf_page_assessment_form($form, &$form_state) {
	$form['#tree'] = TRUE;
	$form['status'] = array('#markup' => sirius_smf_assessment_status_html());

	// Results of the run that just finished.
	if (empty($form_state['input']) && !empty($_SESSION['sirius_smf_assessment_last'])) {
		$last = $_SESSION['sirius_smf_assessment_last'];
		unset($_SESSION['sirius_smf_assessment_last']);

		$html = '<h2>' . t('Results') . '</h2>';
		$html .= '<p>' . t('@account, as of @date, @mode mode. @count employers run, @excluded left out.', array(
			'@account' => $last['account_name'],
			'@date' => $last['asof_date'],
			'@mode' => $last['mode'],
			'@count' => count($last['rows']),
			'@excluded' => count($last['excluded_nids']),
		)) . '</p>';
		if ($last['mode'] != 'live') {
			$html .= '<p><strong>' . t('Test mode: nothing was posted and nothing was recorded.') . '</strong></p>';
		}
		$html .= sirius_smf_assessment_render_rows($last['rows'], $last['mode']);
		$html .= '<hr>';
		$form['results'] = array('#markup' => $html);
	}

	if (empty($form_state['smf_step2'])) {
		//
		// Step 1: which account, which month, which mode
		//

		$form['account_nid'] = array(
			'#type' => 'select',
			'#title' => t('Account'),
			'#options' => array(NULL => t('-- Select --')) + sirius_ledger_account_list(),
			'#required' => TRUE,
			'#description' => t('Each account is run separately.'),
		);

		$form['date'] = array(
			'#type' => 'date_popup',
			'#title' => t('As Of'),
			'#attributes' => array('autocomplete' => 'off'),
			'#date_format' => 'Y-m-d',
			'#required' => TRUE,
			'#description' => t('Must be the 1st of a month. A run as of the 1st assesses the work month two months earlier.'),
		);

		$form['mode'] = array(
			'#title' => t('Mode'),
			'#type' => 'select',
			'#options' => array(
				'test' => t('Test - calculate and show the result, post nothing'),
				'live' => t('Live - post to the ledger'),
			),
		);

		$form['reason'] = array(
			'#type' => 'textfield',
			'#title' => t('Reason, if this is a re-run'),
			'#maxlength' => 100,
			'#description' => t('Leave blank for a first run. If a period was already posted and the amount has changed, this reason goes in the memo of the correction.'),
		);

		$form['submit'] = array('#type' => 'submit', '#value' => t('Next: choose employers'));
		return $form;
	}

	//
	// Step 2: which employers
	//

	$step1 = $form_state['smf_step1'];
	$employers = sirius_smf_assessment_employers($step1['account_nid']);

	$html = '<h2>' . t('Choose employers') . '</h2>';
	$html .= '<p>' . t('@account, as of @date, <strong>@mode</strong> mode.', array(
		'@account' => sirius_node_title($step1['account_nid']),
		'@date' => sirius_smf_assessment_date($step1['asof_ts']),
		'@mode' => $step1['mode'],
	)) . '</p>';
	$html .= '<p>' . t('Every employer with an entry in this account is listed and selected. Untick any employer to leave it out of this run. An employer left out can be run later for the same as-of date.') . '</p>';
	$form['intro'] = array('#markup' => $html);

	// Tick or untick every employer at once. Plain JavaScript, so it does not depend on the jQuery version.
	$js = "var c = document.querySelectorAll('#smf-assessment-employers input[type=checkbox]'); for (var i = 0; i < c.length; i++) { c[i].checked = %s; } return false;";
	$html = '<p>';
	$html .= '<a href="#" class="tool-button" onclick="' . sprintf($js, 'true') . '">' . t('Select all') . '</a> ';
	$html .= '<a href="#" class="tool-button" onclick="' . sprintf($js, 'false') . '">' . t('Deselect all') . '</a>';
	$html .= '</p>';
	$form['select_tools'] = array('#markup' => $html);

	$form['employers'] = array(
		'#type' => 'checkboxes',
		'#prefix' => '<div id="smf-assessment-employers">',
		'#suffix' => '</div>',
		'#title' => t('Employers (@count)', array('@count' => count($employers))),
		'#options' => array_map('check_plain', $employers),
		'#default_value' => array_keys($employers),
	);

	if ($step1['mode'] == 'live') {
		$form['confirm'] = array(
			'#type' => 'checkbox',
			'#title' => t('Yes, post interest and LD to the ledger for the selected employers.'),
			'#required' => TRUE,
		);
	}

	$form['back'] = array(
		'#type' => 'submit',
		'#value' => t('Back'),
		'#limit_validation_errors' => array(),
		'#submit' => array('sirius_smf_page_assessment_form_back'),
	);
	$form['submit'] = array('#type' => 'submit', '#value' => t('Run'));

	return $form;
}

function sirius_smf_page_assessment_form_back($form, &$form_state) {
	unset($form_state['smf_step2']);
	$form_state['rebuild'] = TRUE;
}

function sirius_smf_page_assessment_form_validate($form, &$form_state) {
	if (empty($form_state['smf_step2'])) {
		$asof_ts = sirius_smf_assessment_form_validate_asof($form_state['values']['date'], $form_state['values']['mode']);
		$form_state['smf_asof_ts'] = $asof_ts;
		return;
	}

	// The switch may have been turned off between the two steps.
	$step1 = $form_state['smf_step1'];
	if ($step1['mode'] == 'live' && !Sirius_Smf_Charge_Plugin_Assessment::live_enabled()) {
		form_set_error('', t('Live runs are switched off on this site. Nothing was posted.'));
	}
	if (!array_filter($form_state['values']['employers'])) {
		form_set_error('employers', t('Select at least one employer.'));
	}
}

function sirius_smf_page_assessment_form_submit($form, &$form_state) {
	if (empty($form_state['smf_step2'])) {
		$mode = $form_state['values']['mode'];
		if ($mode != 'live') { $mode = 'test'; }
		$form_state['smf_step1'] = array(
			'account_nid' => $form_state['values']['account_nid'],
			'asof_ts' => $form_state['smf_asof_ts'],
			'mode' => $mode,
			'reason' => trim((string) $form_state['values']['reason']),
		);
		$form_state['smf_step2'] = TRUE;
		$form_state['rebuild'] = TRUE;
		return;
	}

	$step1 = $form_state['smf_step1'];
	$all_nids = array_keys(sirius_smf_assessment_employers($step1['account_nid']));
	$selected_nids = array_values(array_filter($form_state['values']['employers']));
	$selected_nids = array_values(array_intersect($all_nids, $selected_nids));
	$excluded_nids = array_values(array_diff($all_nids, $selected_nids));

	$operations = array();
	foreach ($selected_nids as $employer_nid) {
		$operations[] = array(
			'sirius_smf_page_assessment_batch_employer',
			array($employer_nid, $step1['account_nid'], $step1['asof_ts'], $step1['mode'], $excluded_nids, $step1['reason']),
		);
	}

	$batch = array(
		'title' => t('Running interest and LD'),
		'operations' => $operations,
		'finished' => 'sirius_smf_page_assessment_batch_finished',
		'file' => drupal_get_path('module', 'sirius_smf') . '/sirius_smf.page_assessment.inc',
	);
	batch_set($batch);
}

function sirius_smf_page_assessment_batch_employer($employer_nid, $account_nid, $asof_ts, $mode, $excluded_nids, $reason, &$context) {
	sirius_minilog_reset();
	$row = sirius_smf_assessment_run_employer($employer_nid, $account_nid, $asof_ts, $mode, $reason);
	unset($row['detail']); // the bulk results show totals only

	$context['results']['reason'] = $reason;

	$context['results']['account_nid'] = $account_nid;
	$context['results']['asof_ts'] = $asof_ts;
	$context['results']['mode'] = $mode;
	$context['results']['excluded_nids'] = $excluded_nids;
	$context['results']['rows'][] = $row;
	$context['message'] = t('Ran @employer', array('@employer' => $row['employer_title']));
}

function sirius_smf_page_assessment_batch_finished($success, $results, $operations) {
	if (empty($results['rows'])) {
		drupal_set_message(t('No employers were run.'), 'warning');
		return;
	}

	$rows = $results['rows'];
	$mode = $results['mode'];
	$excluded_nids = $results['excluded_nids'];

	sirius_smf_assessment_log_run($mode, 'all', $results['account_nid'], $results['asof_ts'], $rows, $excluded_nids, $results['reason']);

	$_SESSION['sirius_smf_assessment_last'] = array(
		'account_name' => sirius_node_title($results['account_nid']),
		'asof_date' => sirius_smf_assessment_date($results['asof_ts']),
		'mode' => $mode,
		'excluded_nids' => $excluded_nids,
		'rows' => $rows,
	);

	if (!$success) {
		drupal_set_message(t('The run stopped before every employer was processed. The results below show the employers that were run. Running again for the same as-of date is safe: employers already posted will post nothing.'), 'error');
	} else if ($mode == 'live') {
		drupal_set_message(t('Run complete and recorded.'));
	} else {
		drupal_set_message(t('Test run complete. Nothing was posted.'));
	}
}

///////////////////////////////////////
// Settings: the live switch
///////////////////////////////////////

function sirius_smf_page_assessment_settings() {
	return drupal_get_form('sirius_smf_page_assessment_settings_form');
}

function sirius_smf_page_assessment_settings_form($form, &$form_state) {
	$form['#tree'] = TRUE;
	$form['status'] = array('#markup' => sirius_smf_assessment_status_html());

	// Payment types. Every interest and LD posting carries one of these two types.
	$payment_types = Sirius_Smf_Charge_Plugin_Assessment::payment_type_list();
	$payment_type_names = Sirius_Smf_Charge_Plugin_Assessment::payment_type_names();
	$rows = array();
	foreach ($payment_type_names as $kind => $name) {
		if (isset($payment_types[$kind])) {
			$rows[] = array(check_plain($name), check_plain($payment_types[$kind]['name']), t('Term @tid', array('@tid' => $payment_types[$kind]['tid'])));
		} else {
			$rows[] = array(check_plain($name), '<strong>' . t('Not set up') . '</strong>', '');
		}
	}
	$form['payment_types'] = array(
		'#type' => 'fieldset',
		'#title' => t('Payment types'),
		'#description' => t('Every interest posting carries the Interest payment type, and every LD posting the Liquidated Damages payment type. A later run recognises earlier postings by that type. The types are set up once per site by a developer.'),
	);
	$form['payment_types']['table'] = array('#markup' => theme('table', array('header' => array(t('Posting'), t('Payment type'), ''), 'rows' => $rows)));

	// Changing the live switch or the earliest date needs its own permission. Everyone else who
	// can reach this page sees the current settings and nothing to change.
	if (!user_access('sirius smf assessment settings')) {
		$form['readonly'] = array('#markup' =>
			sirius_fakerender_field('Live runs:', (Sirius_Smf_Charge_Plugin_Assessment::live_enabled() ? t('On') : t('Off - test mode only'))) .
			sirius_fakerender_field('Earliest as-of date for a live run:', check_plain(Sirius_Smf_Charge_Plugin_Assessment::first_asof_date())) .
			'<p>' . t('You do not have permission to change these settings.') . '</p>'
		);
		return $form;
	}

	$form['live'] = array(
		'#type' => 'select',
		'#title' => t('Live runs'),
		'#options' => array(
			'No' => t('Off - test mode only'),
			'Yes' => t('On - live runs post to the ledger'),
		),
		'#default_value' => (Sirius_Smf_Charge_Plugin_Assessment::live_enabled() ? 'Yes' : 'No'),
		'#description' => t('This setting belongs to this site only. Copying code or settings between sites does not change it.'),
	);

	$form['first_asof'] = array(
		'#type' => 'textfield',
		'#title' => t('Earliest as-of date for a live run'),
		'#size' => 10,
		'#default_value' => Sirius_Smf_Charge_Plugin_Assessment::first_asof_date(),
		'#required' => TRUE,
		'#description' => t('YYYY-MM-01. Live runs before this date are refused. Test runs are not limited.'),
	);

	$form['confirm'] = array(
		'#type' => 'checkbox',
		'#title' => t('I understand this controls whether interest and LD can be posted to employer ledgers on this site.'),
		'#required' => TRUE,
	);

	$form['submit'] = array('#type' => 'submit', '#value' => t('Save'));
	return $form;
}

function sirius_smf_page_assessment_settings_form_validate($form, &$form_state) {
	$date = trim($form_state['values']['first_asof']);
	if (!preg_match('/^\d{4}-\d{2}-01$/', $date) || !Sirius_Smf_Charge_Plugin_Assessment::date_to_ts($date)) {
		form_set_error('first_asof', t('Enter the 1st of a month as YYYY-MM-01.'));
	}
}

function sirius_smf_page_assessment_settings_form_submit($form, &$form_state) {
	if (!user_access('sirius smf assessment settings')) {
		drupal_set_message(t('You do not have permission to change these settings. Nothing was changed.'), 'error');
		return;
	}

	$old = array(
		'live' => (Sirius_Smf_Charge_Plugin_Assessment::live_enabled() ? 'Yes' : 'No'),
		'first_asof' => Sirius_Smf_Charge_Plugin_Assessment::first_asof_date(),
	);
	$new = array(
		'live' => ($form_state['values']['live'] == 'Yes' ? 'Yes' : 'No'),
		'first_asof' => trim($form_state['values']['first_asof']),
	);

	sirius_domain_variable_set('sirius_smf_assessment_live', $new['live']);
	sirius_domain_variable_set('sirius_smf_assessment_first_asof', $new['first_asof']);

	if ($old != $new) {
		global $user;
		$json = array('smf_assessment_settings' => array('uid' => $user->uid, 'user_name' => $user->name, 'ts' => time(), 'old' => $old, 'new' => $new));
		sirius_log(
			'smf:assessment',
			'settings',
			"Interest and LD settings changed: live $old[live] to $new[live], earliest as-of $old[first_asof] to $new[first_asof]",
			'',
			'',
			array(),
			NULL,
			$json
		);
	}

	drupal_set_message(t('Settings saved. Live runs are @state.', array('@state' => ($new['live'] == 'Yes' ? t('ON') : t('OFF')))));
}

///////////////////////////////////////
// Rates
///////////////////////////////////////

function sirius_smf_page_assessment_rates() {
	return drupal_get_form('sirius_smf_page_assessment_rates_form');
}

function sirius_smf_page_assessment_rates_form($form, &$form_state) {
	$form['#tree'] = TRUE;

	$kinds = Sirius_Smf_Charge_Plugin_Assessment::rate_kinds();
	$remove_options = array();

	$html = '<p>' . t('A run uses the rate in effect on its as-of date. The same rates apply to every account. Rates are only ever added: a rate that a posted run may have used cannot be changed or removed, and a new rate must take effect after the latest posted run.') . '</p>';
	foreach ($kinds as $kind => $kind_name) {
		$latest = sirius_smf_assessment_rate_latest_posted_asof($kind);
		$html .= '<h2>' . check_plain($kind_name) . '</h2>';
		$html .= '<p>' . ($latest ? t('Latest posted run: as of @date.', array('@date' => $latest)) : t('No runs have been posted yet.')) . '</p>';

		$rows = array();
		foreach (Sirius_Smf_Charge_Plugin_Assessment::rate_history($kind) as $row) {
			$locked = (!empty($row['starting']) || ($latest !== NULL && strcmp($row['effective'], $latest) <= 0));
			if (!$locked) { $remove_options["$kind|$row[effective]"] = "$kind_name: $row[pct]% effective $row[effective]"; }
			$rows[] = array(
				check_plain($row['effective']),
				check_plain($row['pct']) . '%',
				check_plain($row['user_name']),
				(!empty($row['ts']) ? format_date($row['ts'], 'short') : ''),
				check_plain($row['note']),
				($locked ? t('Locked') : t('Not yet used')),
			);
		}
		$html .= theme('table', array('header' => array(t('Effective'), t('Rate'), t('Entered by'), t('Entered'), t('Note'), t('Status')), 'rows' => $rows));
	}
	$form['history'] = array('#markup' => $html);

	$form['add'] = array('#type' => 'fieldset', '#title' => t('Add a rate'));
	$form['add']['kind'] = array(
		'#type' => 'select',
		'#title' => t('Rate'),
		'#options' => array(NULL => t('-- Select --')) + $kinds,
	);
	$form['add']['effective'] = array(
		'#type' => 'textfield',
		'#title' => t('Effective date'),
		'#size' => 10,
		'#description' => t('YYYY-MM-01. Always the 1st of a month. The first run to use it is the run as of this date.'),
	);
	$form['add']['pct'] = array(
		'#type' => 'textfield',
		'#title' => t('Rate (percent)'),
		'#size' => 10,
		'#description' => t('Interest: the percent per month as applied, for example 0.682. Liquidated damages: for example 10.'),
	);
	$form['add']['note'] = array(
		'#type' => 'textfield',
		'#title' => t('Note'),
		'#maxlength' => 255,
		'#description' => t('Why the rate is changing and who approved it.'),
	);
	$form['add']['submit'] = array(
		'#type' => 'submit',
		'#value' => t('Add rate'),
		'#submit' => array('sirius_smf_page_assessment_rates_form_add'),
	);

	if ($remove_options) {
		$form['remove'] = array('#type' => 'fieldset', '#title' => t('Remove a rate entered by mistake'), '#collapsible' => TRUE, '#collapsed' => TRUE);
		$form['remove']['which'] = array(
			'#type' => 'select',
			'#title' => t('Rate'),
			'#options' => array(NULL => t('-- Select --')) + $remove_options,
			'#description' => t('Only rates that no posted run can have used are listed.'),
		);
		$form['remove']['submit'] = array(
			'#type' => 'submit',
			'#value' => t('Remove rate'),
			'#submit' => array('sirius_smf_page_assessment_rates_form_remove'),
		);
	}

	return $form;
}

function sirius_smf_page_assessment_rates_form_add($form, &$form_state) {
	$values = $form_state['values']['add'];
	$result = sirius_smf_assessment_rate_add($values['kind'], trim($values['effective']), trim($values['pct']), $values['note']);
	drupal_set_message(check_plain($result['msg']), ($result['success'] ? 'status' : 'error'));
	if (!$result['success']) { $form_state['rebuild'] = TRUE; }
}

function sirius_smf_page_assessment_rates_form_remove($form, &$form_state) {
	$which = $form_state['values']['remove']['which'];
	if (!$which) {
		drupal_set_message(t('Choose a rate to remove.'), 'error');
		return;
	}
	list($kind, $effective) = explode('|', $which, 2);
	$result = sirius_smf_assessment_rate_remove($kind, $effective);
	drupal_set_message(check_plain($result['msg']), ($result['success'] ? 'status' : 'error'));
}

///////////////////////////////////////
// Purge (stage only)
///////////////////////////////////////

function sirius_smf_page_assessment_purge() {
	return drupal_get_form('sirius_smf_page_assessment_purge_form');
}

function sirius_smf_page_assessment_purge_form($form, &$form_state) {
	if (!sirius_smf_assessment_purge_allowed()) {
		$form['intro'] = array('#markup' => '<p>' . t('Purging is only available on the stage site.') . '</p>');
		return $form;
	}

	$html = '<p><strong>' . t('Stage only.') . '</strong> ' . t('This deletes every interest and LD entry from the ledger, including re-run corrections, so testing can start clean. It cannot be undone. Rates, settings and run records are kept.') . '</p>';

	$summary = sirius_smf_assessment_purge_summary();
	$rows = array();
	$total = 0;
	foreach ($summary as $hr) {
		$total += $hr['c'];
		$rows[] = array(check_plain(sirius_node_title($hr['ledger_account'])), number_format($hr['c']), number_format($hr['p']), number_format($hr['s'], 2));
	}
	if (!$total) {
		$html .= '<p>' . t('There are no interest or LD entries to delete.') . '</p>';
		$form['intro'] = array('#markup' => $html);
		return $form;
	}
	$html .= theme('table', array('header' => array(t('Account'), t('Entries'), t('Employers'), t('Net amount')), 'rows' => $rows));
	$form['intro'] = array('#markup' => $html);

	$form['confirm'] = array(
		'#type' => 'textfield',
		'#title' => t('Type PURGE to confirm'),
		'#size' => 10,
		'#required' => TRUE,
	);
	$form['submit'] = array('#type' => 'submit', '#value' => t('Delete @count entries', array('@count' => number_format($total))));
	return $form;
}

function sirius_smf_page_assessment_purge_form_validate($form, &$form_state) {
	if (trim($form_state['values']['confirm']) !== 'PURGE') {
		form_set_error('confirm', t('Type PURGE, in capitals, to confirm.'));
	}
}

function sirius_smf_page_assessment_purge_form_submit($form, &$form_state) {
	$result = sirius_smf_assessment_purge();
	drupal_set_message(check_plain($result['msg']), ($result['success'] ? 'status' : 'error'));
}
