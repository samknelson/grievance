<?php

/**
 * Settings for the Accrual Backfill Queue (sirius/ledger/statement-month/backfill).
 */

function sirius_ledger_statement_month_config($form, &$form_state) {
	// The menu title is just "Settings", because it doubles as a button label on the config links page.
	drupal_set_title(t('Accrual Backfill Queue Settings'));

	$form['intro'] = array(
		'#markup' => '<p>' . l(t('Back to the Accrual Backfill Queue'), 'sirius/ledger/statement-month/backfill') . '</p>',
	);

	$form['match'] = array(
		'#type' => 'fieldset',
		'#title' => t('Prior-Month Match'),
		'#description' => t('Each payment in the queue is compared to what the employer was charged for the month, or months, before the payment. An exact match is highlighted green. These settings control how far back to look, the other two highlights, and the match filter. Yellow is checked first, so a payment that qualifies for both yellow and red is yellow.'),
	);

	$name = sirius_domain_variable_name('sirius_ledger_statement_month_match_lookback');
	$form['match'][$name] = array(
		'#type' => 'select',
		'#title' => t('Look back this many months'),
		'#options' => drupal_map_assoc(range(1, SIRIUS_LEDGER_STATEMENT_MONTH_MATCH_LOOKBACK_MAX)),
		'#default_value' => variable_get($name, SIRIUS_LEDGER_STATEMENT_MONTH_MATCH_LOOKBACK),
		'#description' => t('1 checks only the month before the payment. 3 checks each of the three months before it, and highlights every one that matches. The month of the payment itself is never checked.'),
	);

	$name = sirius_domain_variable_name('sirius_ledger_statement_month_match_near');
	$form['match'][$name] = array(
		'#type' => 'textfield',
		'#title' => t('Yellow: within this many dollars'),
		'#default_value' => variable_get($name, SIRIUS_LEDGER_STATEMENT_MONTH_MATCH_NEAR),
		'#size' => 6,
		'#field_prefix' => '$',
		'#element_validate' => array('sirius_ledger_statement_month_match_setting_validate'),
		'#description' => t('Enter 0 to turn the yellow highlight off.'),
	);

	$name = sirius_domain_variable_name('sirius_ledger_statement_month_match_far_pct');
	$form['match'][$name] = array(
		'#type' => 'textfield',
		'#title' => t('Red: within this percentage of the payment amount'),
		'#default_value' => variable_get($name, SIRIUS_LEDGER_STATEMENT_MONTH_MATCH_FAR_PCT),
		'#size' => 6,
		'#field_suffix' => '%',
		'#element_validate' => array('sirius_ledger_statement_month_match_setting_validate'),
		'#description' => t('Enter 0 to turn the red highlight off.'),
	);

	if (sirius_ledger_payment_category_enabled()) {
		$form['category'] = array(
			'#type' => 'fieldset',
			'#title' => t('Payment Category'),
			'#description' => t('Payments and charges in one account carry a category (@categories). Payments in that account with no category are listed in the queue under "Payments that need a category". No other account is ever asked for a category.', array('@categories' => join(', ', sirius_ledger_payment_category_options()))),
		);

		$name = sirius_domain_variable_name('sirius_ledger_payment_category_account');
		$form['category'][$name] = array(
			'#type' => 'select',
			'#title' => t('Account that needs a category'),
			'#options' => array('' => t('-- None --')) + sirius_ledger_account_list(),
			'#default_value' => variable_get($name, ''),
		);
	}

	return system_settings_form($form);
}
