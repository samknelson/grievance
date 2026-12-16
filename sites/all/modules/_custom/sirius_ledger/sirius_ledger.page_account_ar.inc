<?php

function sirius_ledger_node_tab_account_ar($account_node) {
	$entries = sirius_ledger_ar_fetch(array('ledger_account' => $account_node->nid, 'limit' => 1000));
	return sirius_ledger_ar_render($entries, array('hide_id' => TRUE));
}

function sirius_ledger_node_tab_account_ar_export_form($form, &$form_state, $account_node) {
	$form_state['account_nid'] = $account_node->nid;

	$years = array();
	$year_now = date('Y');
	for ($i=$year_now-20; $i<=$year_now; ++$i) {
		$years[$i] = $i;
	}

	$form['year'] = array(
		'#type' => 'select',
		'#title' => t('Year'),
		'#options' => $years,
		'#default_value' => $year_now - 1,
	);

	$form['this_account_only'] = array(
		'#type' => 'checkbox',
		'#title' => t('Only this account'),
		'#description' => t('Leave unchecked to export every account, as before.'),
		'#default_value' => FALSE,
	);

	$form['submit'] = array(
		'#type' => 'submit',
		'#value' => t('Submit'),
	);

	return $form;
}

function sirius_ledger_node_tab_account_ar_export_form_submit($form, &$form_state) {
	$account_nid = $form_state['account_nid'];
	$year = $form_state['values']['year'];

	// Historically this export has always covered every account (the account filter was
	// never applied), and staff rely on that. "Only this account" narrows it on request.
	$filter_account = NULL;
	if ($form_state['values']['this_account_only']) { $filter_account = $account_nid; }

	// A full year can be hundreds of thousands of rows; don't let the PHP time limit cut the download off.
	drupal_set_time_limit(0);

	$header = array(
		'account' => 'Account',
		'id' => 'Id',
		'date' => 'Date',
		'amount' => 'Amount',
		'participant' => 'Participant',
		'reference' => 'Reference',
		'memo' => 'Memo',
		'payment_received' => 'Payment Received',
		'payment_posted' => 'Payment Posted',
	);

	$fp = fopen('php://output', 'w');
	$filename = "ar_export_$year.csv";
	drupal_add_http_header('Content-Type', 'text/csv');
	drupal_add_http_header('Content-Disposition', 'attachment;filename=' . $filename);
	fputcsv($fp, array_values($header));

	// Work one month at a time, newest first (same order as before), so only one
	// month of rows is ever held in memory.
	for ($month = 12; $month >= 1; --$month) {
		$ledger_ts_min = mktime(0, 0, 0, $month, 1, $year);
		$ledger_ts_max = mktime(0, 0, 0, $month + 1, 1, $year) - 1;

		$stmt = sirius_ledger_ar_fetch(
			array(
				'ledger_account' => $filter_account,
				'limit' => 1000000000,
				'ledger_ts_min' => $ledger_ts_min,
				'ledger_ts_max' => $ledger_ts_max,
				'return' => 'stmt',
			)
		);
		$entries = $stmt->fetchAll(PDO::FETCH_ASSOC);
		if (!$entries) { continue; }

		$ref_nids = array();
		foreach ($entries as $entry) {
			if ($entry['ledger_reference']) { $ref_nids[$entry['ledger_reference']] = TRUE; }
		}
		$payment_dates = sirius_ledger_node_tab_account_ar_export_payment_dates(array_keys($ref_nids));

		foreach ($entries as $entry) {
			$row = array();
			$row[] = $entry['account_title'];
			$row[] = $entry['ledger_id'];
			$row[] = date('m/d/Y h:i A', $entry['ledger_ts']);
			$row[] = round(-1 * $entry['ledger_amount'], 2);
			$row[] = $entry['participant_title'];
			$row[] = $entry['reference_title'];
			$row[] = $entry['ledger_memo'];

			$ref_nid = $entry['ledger_reference'];
			if ($ref_nid && isset($payment_dates[$ref_nid])) {
				$row[] = $payment_dates[$ref_nid]['received'];
				$row[] = $payment_dates[$ref_nid]['posted'];
			} else {
				$row[] = '';
				$row[] = '';
			}

			fputcsv($fp, $row);
		}

		unset($entries, $ref_nids, $payment_dates);
		flush();
	}

	fclose($fp);
	exit();
}

/**
 * Payment received / posted dates for the sirius_payment nodes among $nids, read
 * straight from the field tables in batches. This replaces a node_load() per row,
 * which kept every node in Drupal's static cache and ran out of memory.
 * Returns array(nid => array('received' => ..., 'posted' => ...)) for payments only.
 */
function sirius_ledger_node_tab_account_ar_export_payment_dates($nids) {
	$result = array();
	foreach (array_chunk($nids, 1000) as $chunk) {
		$sql = "select node.nid, ";
		$sql .= "field_data_field_sirius_datetime_created.field_sirius_datetime_created_value as received, ";
		$sql .= "field_data_field_sirius_datetime.field_sirius_datetime_value as posted ";
		$sql .= "from node ";
		$sql .= "left join field_data_field_sirius_datetime_created on field_data_field_sirius_datetime_created.entity_type = 'node' and field_data_field_sirius_datetime_created.entity_id = node.nid and field_data_field_sirius_datetime_created.delta = 0 ";
		$sql .= "left join field_data_field_sirius_datetime on field_data_field_sirius_datetime.entity_type = 'node' and field_data_field_sirius_datetime.entity_id = node.nid and field_data_field_sirius_datetime.delta = 0 ";
		$sql .= "where node.nid in (:nids) ";
		$sql .= "and node.type = 'sirius_payment' ";
		$stmt = sirius_sql_query($sql, array(':nids' => $chunk));
		while ($hr = $stmt->fetchAssoc()) {
			$result[$hr['nid']] = array('received' => $hr['received'], 'posted' => $hr['posted']);
		}
	}
	return $result;
}
