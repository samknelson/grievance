<?php

function sirius_smf_page_register_config() {
	return drupal_get_form('sirius_smf_page_register_config_form');
}

function sirius_smf_page_register_config_form($form, &$form_state) {
	$templates = sirius_letter_template_list('sirius_worker');
	if (!$templates) { return sirius_form_error("No letter templates are available. Make sure that at least one letter template is assigned to the content type \"worker\"."); }

	$template_options = array();
	foreach ($templates as $template_nid => $template_node) { $template_options[$template_nid] = $template_node->title; }

	$variable_name = sirius_domain_variable_name('sirius_smf_register_letter_postal');
	$form[$variable_name] = array(
		'#type' => 'select',
		'#title' => t('Send Postal Mail On Registration?'),
		'#default_value' => variable_get($variable_name, NULL),
		'#options' => array(NULL => t('-- Select --')) + array('No' => t('No'), 'Yes' => t('Yes')),
		'#description' => t('Send a postal letter to users when they reigster?'),
	);

	$variable_name = sirius_domain_variable_name('sirius_smf_register_letter_postal_template_nid');
	$form[$variable_name] = array(
		'#type' => 'select',
		'#title' => t('Postal Letter Template'),
		'#default_value' => variable_get($variable_name, NULL),
		'#options' => array(NULL => t('-- Select --')) + $template_options,
		'#description' => t('Select the letter that will be sent to new users.'),
	);

	return system_settings_form($form);
}
