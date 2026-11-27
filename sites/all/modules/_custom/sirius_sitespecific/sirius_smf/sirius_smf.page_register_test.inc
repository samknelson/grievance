<?php

function sirius_smf_page_register_test() {
	return drupal_get_form('sirius_smf_page_register_test_form');
}

function sirius_smf_page_register_test_form($form, &$form_state) {
	$form['#tree'] = TRUE;

	$form['account_uid'] = array(
		'#type' => 'textfield',
		'#size' => 4,
		'#required' => TRUE,
		'#title' => 'User UID',
		'#description' => t('Sent a registration letter to the user with the specified UID. (NOT a worker NID)'),
	);

	$form['submit'] = array(
		'#type' => 'submit',
		'#value' => t('Submit'),
	);

	if ($form_state['submitted']) {
		$log = sirius_minilog_render_html();

		$html = '<hr><h2>' . t('Results') . '</h2>';
		$html .= sirius_minilog_render_html();
		$form['results'] = array('#markup' => $html);
	}

	return $form;
}

function sirius_smf_page_register_test_form_submit($form, &$form_state) {
  $form_state['rebuild'] = TRUE;

  $register = Sirius_Smf_Register::getInstance();
  $result = sirius_result_create($register->send_postal($form_state['values']['account_uid']));
  sirius_minilog($result->msg());
  $result->drupalSetMessage();
}