<?php

// One-off: create the three new fields on payments (sirius_payment) directly, WITHOUT reverting the
// grievance_content_types feature.
//
//   field_sirius_statement_month    Statement Month (month / year)
//   field_sirius_statement_defer    Defer to S2 (No / Yes)
//   field_sirius_payment_category   Category (COBRA, Domestic Partnership, EE Contribution, EE Hours Purchase)
//
// It touches nothing else: no other field, content type or view is read, compared or changed. A field
// or instance that already exists is left exactly as it is; the script only reports whether its
// settings match the definitions below. So it is safe to run any number of times, and running it in
// test mode on two sites is how to confirm that they have identical settings.
//
// The definitions below are the same ones that are in the grievance_content_types feature export.
//
// Test (reports what it would do, creates nothing):
// drush --user=1 php-eval "sirius_require('sirius_smf', 'sirius_smf.oneoff_payment_fields.inc'); sirius_smf_oneoff_payment_fields('test');"
//
// Live:
// drush --user=1 php-eval "sirius_require('sirius_smf', 'sirius_smf.oneoff_payment_fields.inc'); sirius_smf_oneoff_payment_fields('live');"
//
// Then: drush cc all

function sirius_smf_oneoff_payment_fields($mode = 'test') {
	if ($mode != 'live') { $mode = 'test'; }
	$is_live = ($mode == 'live');
	print "Mode: $mode\n";

	foreach (array('date', 'list', 'options') as $module) {
		if (!module_exists($module)) {
			print "Module [$module] is not enabled. Nothing done.\n";
			return;
		}
	}
	$bundles = field_info_bundles('node');
	if (!isset($bundles['sirius_payment'])) {
		print "Content type [sirius_payment] not found. Nothing done.\n";
		return;
	}

	$bases = array();
	$instances = array();

	$bases['field_sirius_statement_month'] = array(
	  'active' => 1,
	  'cardinality' => 1,
	  'deleted' => 0,
	  'entity_types' => array(),
	  'field_name' => 'field_sirius_statement_month',
	  'indexes' => array(
	    'value' => array(
	      0 => 'value',
	    ),
	  ),
	  'locked' => 0,
	  'module' => 'date',
	  'settings' => array(
	    'cache_count' => 4,
	    'cache_enabled' => 0,
	    'granularity' => array(
	      'day' => 0,
	      'hour' => 0,
	      'minute' => 0,
	      'month' => 'month',
	      'second' => 0,
	      'year' => 'year',
	    ),
	    'timezone_db' => '',
	    'todate' => '',
	    'tz_handling' => 'none',
	  ),
	  'translatable' => 0,
	  'type' => 'datetime',
	);

	$bases['field_sirius_statement_defer'] = array(
	  'active' => 1,
	  'cardinality' => 1,
	  'deleted' => 0,
	  'entity_types' => array(),
	  'field_name' => 'field_sirius_statement_defer',
	  'indexes' => array(
	    'value' => array(
	      0 => 'value',
	    ),
	  ),
	  'locked' => 0,
	  'module' => 'list',
	  'settings' => array(
	    'allowed_values' => array(
	      'No' => 'No',
	      'Yes' => 'Yes',
	    ),
	    'allowed_values_function' => '',
	  ),
	  'translatable' => 0,
	  'type' => 'list_text',
	);

	$bases['field_sirius_payment_category'] = array(
	  'active' => 1,
	  'cardinality' => 1,
	  'deleted' => 0,
	  'entity_types' => array(),
	  'field_name' => 'field_sirius_payment_category',
	  'indexes' => array(
	    'value' => array(
	      0 => 'value',
	    ),
	  ),
	  'locked' => 0,
	  'module' => 'list',
	  'settings' => array(
	    'allowed_values' => array(
	      'cobra' => 'COBRA',
	      'domestic_partnership' => 'Domestic Partnership',
	      'ee_contribution' => 'EE Contribution',
	      'ee_hours_purchase' => 'EE Hours Purchase',
	    ),
	    'allowed_values_function' => '',
	  ),
	  'translatable' => 0,
	  'type' => 'list_text',
	);

	$instances['field_sirius_statement_month'] = array(
	  'bundle' => 'sirius_payment',
	  'deleted' => 0,
	  'description' => '',
	  'display' => array(
	    'default' => array(
	      'label' => 'inline',
	      'module' => 'date',
	      'settings' => array(
	        'custom_date_format' => '',
	        'field_delimiter' => '',
	        'format_type' => 'long',
	        'fromto' => 'both',
	        'multiple_from' => '',
	        'multiple_number' => '',
	        'multiple_to' => '',
	        'show_remaining_days' => FALSE,
	      ),
	      'type' => 'date_default',
	      'weight' => 11,
	    ),
	    'teaser' => array(
	      'label' => 'above',
	      'settings' => array(),
	      'type' => 'hidden',
	      'weight' => 0,
	    ),
	  ),
	  'ds_extras_field_template' => '',
	  'entity_type' => 'node',
	  'field_name' => 'field_sirius_statement_month',
	  'label' => 'Statement Month',
	  'required' => 0,
	  'settings' => array(
	    'default_value' => 'blank',
	    'default_value2' => 'same',
	    'default_value_code' => '',
	    'default_value_code2' => '',
	    'user_register_form' => FALSE,
	  ),
	  'widget' => array(
	    'active' => 1,
	    'module' => 'date',
	    'settings' => array(
	      'increment' => 15,
	      'input_format' => 'm/d/Y - H:i:s',
	      'input_format_custom' => '',
	      'label_position' => 'above',
	      'no_fieldset' => 0,
	      'text_parts' => array(),
	      'year_range' => '-10:+3',
	    ),
	    'type' => 'date_select',
	    'weight' => 12,
	  ),
	);

	$instances['field_sirius_statement_defer'] = array(
	  'bundle' => 'sirius_payment',
	  'default_value' => NULL,
	  'deleted' => 0,
	  'description' => '',
	  'display' => array(
	    'default' => array(
	      'label' => 'inline',
	      'module' => 'list',
	      'settings' => array(
	        'field_delimiter' => '',
	      ),
	      'type' => 'list_default',
	      'weight' => 12,
	    ),
	    'teaser' => array(
	      'label' => 'above',
	      'settings' => array(),
	      'type' => 'hidden',
	      'weight' => 0,
	    ),
	  ),
	  'ds_extras_field_template' => '',
	  'entity_type' => 'node',
	  'field_name' => 'field_sirius_statement_defer',
	  'label' => 'Defer to S2',
	  'required' => 0,
	  'settings' => array(
	    'user_register_form' => FALSE,
	  ),
	  'widget' => array(
	    'active' => 1,
	    'module' => 'options',
	    'settings' => array(
	      'content_taxonomy_opt_groups' => FALSE,
	    ),
	    'type' => 'options_select',
	    'weight' => 13,
	  ),
	);

	$instances['field_sirius_payment_category'] = array(
	  'bundle' => 'sirius_payment',
	  'default_value' => NULL,
	  'deleted' => 0,
	  'description' => '',
	  'display' => array(
	    'default' => array(
	      'label' => 'inline',
	      'module' => 'list',
	      'settings' => array(
	        'field_delimiter' => '',
	      ),
	      'type' => 'list_default',
	      'weight' => 13,
	    ),
	    'teaser' => array(
	      'label' => 'above',
	      'settings' => array(),
	      'type' => 'hidden',
	      'weight' => 0,
	    ),
	  ),
	  'ds_extras_field_template' => '',
	  'entity_type' => 'node',
	  'field_name' => 'field_sirius_payment_category',
	  'label' => 'Category',
	  'required' => 0,
	  'settings' => array(
	    'user_register_form' => FALSE,
	  ),
	  'widget' => array(
	    'active' => 1,
	    'module' => 'options',
	    'settings' => array(
	      'content_taxonomy_opt_groups' => FALSE,
	    ),
	    'type' => 'options_select',
	    'weight' => 14,
	  ),
	);

	foreach ($bases as $field_name => $base) {
		print "\n$field_name\n";

		// The field itself
		$field = field_info_field($field_name);
		if ($field) {
			$diffs = sirius_smf_oneoff_payment_fields_diff($base, $field);
			print "  Field: already exists, left alone. " . ($diffs ? "SETTINGS DIFFER at: " . join(', ', $diffs) : "Settings match.") . "\n";
		} else if ($is_live) {
			try {
				field_create_field($base);
				print "  Field: created.\n";
			} catch (Exception $e) {
				print "  Field: FAILED to create: " . $e->getMessage() . "\n";
				continue;
			}
		} else {
			print "  Field: does not exist; would be created.\n";
		}

		// The field on the payment content type
		$instance = field_info_instance('node', $field_name, 'sirius_payment');
		if ($instance) {
			$diffs = sirius_smf_oneoff_payment_fields_diff($instances[$field_name], $instance);
			print "  On payments: already exists, left alone. " . ($diffs ? "SETTINGS DIFFER at: " . join(', ', $diffs) : "Settings match.") . "\n";
		} else if ($is_live) {
			try {
				field_create_instance($instances[$field_name]);
				print "  On payments: created.\n";
			} catch (Exception $e) {
				print "  On payments: FAILED to create: " . $e->getMessage() . "\n";
			}
		} else {
			print "  On payments: does not exist; would be created.\n";
		}
	}

	print "\n" . ($is_live ? "Done. Now run: drush cc all" : "Test mode: nothing was changed.") . "\n";
}

/**
 * Where does a live field (or instance) differ from its definition? Only the keys that the definition
 * sets are compared; Drupal adds plenty of its own. Returns a list of paths, e.g. "settings/granularity/day".
 */

function sirius_smf_oneoff_payment_fields_diff($definition, $live, $path = '') {
	$diffs = array();
	foreach ($definition as $key => $value) {
		$sub_path = ($path === '' ? $key : "$path/$key");
		if (!is_array($live) || !array_key_exists($key, $live)) {
			// A key that is simply absent is only a difference if the definition sets something.
			if ($value !== NULL && $value !== '' && $value !== array()) { $diffs[] = "$sub_path (missing)"; }
			continue;
		}
		if (is_array($value)) {
			$diffs = array_merge($diffs, sirius_smf_oneoff_payment_fields_diff($value, $live[$key], $sub_path));
		} else if ($value != $live[$key]) {
			$diffs[] = $sub_path;
		}
	}
	return $diffs;
}
