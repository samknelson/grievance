<?php

function sirius_smf_node_tab_ea_interest_access($ea_node) {
	return ($ea_node->field_sirius_category['und'][0]['value'] == 'ledger:ea');
}

function sirius_smf_node_tab_ea_interest_form($form, &$form_state, $ea_node) {
	sirius_require('sirius_smf', 'sirius_smf.assessment.inc');

	$form['#tree'] = TRUE;
	$form_state['ea_nid'] = $ea_node->nid;
	$form['status'] = array('#markup' => sirius_smf_assessment_status_html());

	$form['date'] = array(
		'#type' => 'date_popup',
		'#title' => t('As Of'),
		'#attributes' => array('autocomplete' => 'off'),
		'#date_format' => 'Y-m-d',
		'#required' => TRUE,
		'#description' => t('Must be the 1st of a month. A run as of the 1st assesses the work month two months earlier.'),
	);

	$form['mode'] = array(
		'#title' => 'Mode',
		'#type' => 'select',
		'#options' => array(
			'test' => 'Test - calculate and show the result, post nothing',
			'live' => 'Live - post to the ledger',
		),
	);

	$form['reason'] = array(
		'#type' => 'textfield',
		'#title' => t('Reason, if this is a re-run'),
		'#maxlength' => 100,
		'#description' => t('Leave blank for a first run. If a period was already posted and the amount has changed, this reason goes in the memo of the correction.'),
	);

	$form['submit'] = array('#type' => 'submit', '#value' => t('Submit'));

	if ($form_state['submitted']) {
		$html = '<hr><h2>' . t('Results') . '</h2>';
		if (!empty($form_state['smf_rows'])) {
			if ($form_state['smf_mode'] != 'live') { $html .= '<p><strong>' . t('Test mode: nothing was posted and nothing was recorded.') . '</strong></p>'; }
			$html .= sirius_smf_assessment_render_rows($form_state['smf_rows'], $form_state['smf_mode']);
		}
		$form['results'] = array('#markup' => $html);

		// The worked calculation, closed until someone wants to see the math.
		if (!empty($form_state['smf_rows'])) {
			$breakdown = sirius_smf_assessment_render_breakdown(reset($form_state['smf_rows']), $form_state['smf_mode'], $form_state['smf_reason']);
			if ($breakdown) {
				$form['breakdown'] = array(
					'#type' => 'fieldset',
					'#title' => t('How this was calculated'),
					'#collapsible' => TRUE,
					'#collapsed' => TRUE,
				);
				$form['breakdown']['content'] = array('#markup' => $breakdown);
			}
		}

		$form['log'] = array(
			'#type' => 'fieldset',
			'#title' => t('Technical log'),
			'#collapsible' => TRUE,
			'#collapsed' => TRUE,
		);
		$form['log']['content'] = array('#markup' => sirius_minilog_render_html());
	}

	return $form;
}

function sirius_smf_node_tab_ea_interest_form_validate($form, &$form_state) {
	sirius_require('sirius_smf', 'sirius_smf.assessment.inc');
	$form_state['smf_asof_ts'] = sirius_smf_assessment_form_validate_asof($form_state['values']['date'], $form_state['values']['mode']);
}

function sirius_smf_node_tab_ea_interest_form_submit($form, &$form_state) {
	sirius_require('sirius_smf', 'sirius_smf.assessment.inc');

	$ea_node = node_load($form_state['ea_nid']);
	$ea = Sirius_Ledger_EA::getInstance();
	$account_node = $ea->account_node($ea_node);
	$employer_node = $ea->entity_node($ea_node);

	$mode = $form_state['values']['mode'];
	if ($mode != 'live') { $mode = 'test'; }
	$asof_ts = $form_state['smf_asof_ts'];

	$form_state['rebuild'] = TRUE;
	$reason = trim((string) $form_state['values']['reason']);
	$row = sirius_smf_assessment_run_employer($employer_node->nid, $account_node->nid, $asof_ts, $mode, $reason);
	sirius_smf_assessment_log_run($mode, 'employer', $account_node->nid, $asof_ts, array($row), array(), $reason);
	$form_state['smf_rows'] = array($row);
	$form_state['smf_mode'] = $mode;
	$form_state['smf_reason'] = $reason;
}
