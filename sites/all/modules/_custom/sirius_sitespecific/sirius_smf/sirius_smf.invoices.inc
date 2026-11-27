<?php

/**
 * The SMF employer invoice.
 *
 * Same entries and the same balances as the standard invoice, laid out so an employer can see
 * what makes up the amount due: the month's contributions, adjustments, interest, liquidated
 * damages and payments, each with its own subtotal, and the math behind each interest and
 * liquidated damages line.
 *
 * Contributions are listed one row per worker, with the worker ID the employer used in their
 * hours upload (SSN shown as its last four digits), so the employer can match each row to their
 * own file. Anything that did not come from the main hours upload for the period is listed
 * separately under adjustments, with a link to the file or record it came from.
 *
 * Amounts are shown from the employer's side: what is owed is positive, a payment or credit is
 * negative. Nothing here writes to the ledger.
 *
 * Invoices for anything other than an employer use the standard layout.
 */

sirius_require('sirius_ledger', 'sirius_ledger.invoices.inc');

class Sirius_Smf_Ledger_Invoices extends Sirius_Ledger_Invoices {
	/**
	 * The sections of the invoice, in the order shown.
	 */

	public function smf_sections() {
		return array(
			'charges' => array(
				'title' => t('Contributions billed this month'),
				'empty' => t('No contributions were billed this month.'),
				'note' => t('One row per worker, from your hours upload for the period. Worker ID is the ID your upload file used: the last four digits of the SSN, or your employee ID.'),
			),
			'adjustments' => array(
				'title' => t('Adjustments'),
				'note' => t('Charges and credits that did not come from the main hours upload: correction files, changes to hours already billed, and adjustments entered by the Fund. The source of each is shown.'),
			),
			'interest' => array(
				'title' => t('Interest'),
				'note' => t('Interest is charged each month on the full unpaid balance for as long as it remains unpaid. It is assessed on the 1st of the month for the work month two months earlier, so the interest on this invoice relates to an earlier month than the contributions above.'),
			),
			'ld' => array(
				'title' => t('Liquidated damages'),
				'note' => t('Liquidated damages are a one-time charge on the part of a work month\'s contributions that was still unpaid when it was assessed. They are assessed on the 1st of the month for the work month two months earlier.'),
			),
			'payments' => array(
				'title' => t('Payments received'),
				'empty' => t('No payments were received this month.'),
			),
		);
	}

	/**
	 * Sort the invoice's entries into sections. Uses the same rules as the interest and LD run:
	 * interest and liquidated damages by payment type, adjustments by payment type (or, for
	 * system-written corrections, by memo), and everything else by sign.
	 */

	public function smf_classify($items) {
		sirius_require('sirius_smf', 'sirius_smf.charge_plugin_assessment.inc');
		sirius_require('sirius_smf', 'sirius_smf.charge_plugin_interest.inc');
		$plugin = Sirius_Smf_Charge_Plugin_Interest::getInstance();

		$kind_by_tid = array();
		foreach (Sirius_Smf_Charge_Plugin_Assessment::payment_type_list() as $kind => $payment_type) {
			$kind_by_tid[$payment_type['tid']] = $kind;
		}

		// Oldest first.
		usort($items, function($a, $b) {
			if ($a['ledger_ts'] != $b['ledger_ts']) { return ($a['ledger_ts'] < $b['ledger_ts'] ? -1 : 1); }
			return ($a['ledger_id'] < $b['ledger_id'] ? -1 : 1);
		});

		$payment_types = $plugin->payment_types($items);

		$result = array();
		foreach (array_keys($this->smf_sections()) as $section) { $result[$section] = array('items' => array(), 'total' => 0); }

		foreach ($items as $item) {
			$json = $item['ledger_json'];
			if (!is_array($json)) { $json = json_decode((string) $json, TRUE); }
			if (!is_array($json)) { $json = array(); }
			$item['ledger_json'] = $json;
			$amt = (float) $item['ledger_amount'];

			$tid = NULL;
			if (!empty($json['payment_type']['tid'])) {
				$tid = (int) $json['payment_type']['tid'];
			} else if ($item['ledger_reference'] && isset($payment_types[$item['ledger_reference']])) {
				$tid = (int) $payment_types[$item['ledger_reference']]['tid'];
			}

			if ($tid && isset($kind_by_tid[$tid])) {
				$section = $kind_by_tid[$tid];
			} else if ($plugin->is_adjustment($item, $payment_types)) {
				$section = 'adjustments';
			} else if ($amt < 0) {
				$section = 'payments';
			} else {
				$section = 'charges';
			}

			$result[$section]['items'][] = $item;
			$result[$section]['total'] += $amt;
		}

		foreach ($result as $section => $record) { $result[$section]['total'] = round($record['total'], 2); }
		return $result;
	}

	/**
	 * Show an uploaded worker ID. An SSN is cut to its last four digits; an employee ID is shown as it is.
	 */

	public function smf_mask_id($value, $pk) {
		$value = trim((string) $value);
		if ($value === '') { return ''; }
		if ($pk != 'ssn') { return $value; }
		$digits = preg_replace('/[^0-9]/', '', $value);
		if (strlen($digits) < 4) { return 'xxx-xx-xxxx'; }
		return 'xxx-xx-' . substr($digits, -4);
	}

	/**
	 * The worker rows of one upload file: worker nid => array('id' => masked ID as uploaded, 'name' => name as uploaded).
	 */

	public function smf_feed_workers($feed_node) {
		$json = sirius_json_get($feed_node);
		$type = $feed_node->field_sirius_type['und'][0]['value'];
		$data = (isset($json['wizard'][$type]) ? $json['wizard'][$type] : array());
		$pk = (isset($data['pk']) ? $data['pk'] : '');

		$workers = array();
		if (empty($data['records']['rows']) || !is_array($data['records']['rows'])) { return $workers; }
		foreach ($data['records']['rows'] as $row) {
			if (empty($row['worker_nid'])) { continue; }
			$workers[$row['worker_nid']] = array(
				'id' => $this->smf_mask_id(isset($row[$pk]) ? $row[$pk] : '', $pk),
				'name' => trim((isset($row['name_first']) ? $row['name_first'] : '') . ' ' . (isset($row['name_last']) ? $row['name_last'] : '')),
			);
		}
		return $workers;
	}

	/**
	 * The hours upload for one employer and work month: the main file and any correction files,
	 * each with its worker rows. Read-only; never creates an upload.
	 */

	public function smf_upload($employer_nid, $year, $month) {
		$cache = &drupal_static('sirius_smf_invoice_upload', array());
		$key = "$employer_nid/$year/$month";
		if (isset($cache[$key])) { return $cache[$key]; }

		sirius_require('sirius_smf', 'sirius_smf.ehrs.inc');
		$ehrs_monthly = Sirius_Smf_Ehrs_Monthly::getInstance();

		$result = array('eup_nid' => NULL, 'main' => NULL, 'corrections' => array());
		$eup_node = $ehrs_monthly->fetch($employer_nid, (int) $year, (int) $month, FALSE);
		if ($eup_node) {
			$result['eup_nid'] = $eup_node->nid;
			foreach (sirius_log_handlers($eup_node, 'sirius_feed') as $feed_nid => $feed_node) {
				$type = $feed_node->field_sirius_type['und'][0]['value'];
				$record = array('feed_nid' => $feed_nid, 'created' => $feed_node->created, 'workers' => $this->smf_feed_workers($feed_node));
				if ($type == $ehrs_monthly->feed_type()) {
					if (!$result['main']) { $result['main'] = $record; }
				} else if ($type == $ehrs_monthly->feed_type_correction()) {
					$result['corrections'][$feed_nid] = $record;
				}
			}
			// Oldest correction first.
			uasort($result['corrections'], function($a, $b) { return ($a['created'] < $b['created'] ? -1 : 1); });
		}

		return ($cache[$key] = $result);
	}

	/**
	 * Add the member detail to each contribution and adjustment: the worker, the worker ID as
	 * uploaded, the pay period, and where the entry came from. Entries that did not come from the
	 * main hours upload are moved from contributions to adjustments.
	 */

	public function smf_member_detail($employer_nid, $classified) {
		// Which entries point at a pay period, and whose and when.
		$nids = array();
		foreach (array('charges', 'adjustments') as $section) {
			foreach ($classified[$section]['items'] as $item) {
				if ($item['ledger_reference']) { $nids[$item['ledger_reference']] = (int) $item['ledger_reference']; }
			}
		}

		$payperiods = array();
		foreach (array_chunk(array_values($nids), 1000) as $chunk) {
			$sql = "select node.nid, field_sirius_worker_target_id as worker_nid, field_sirius_date_start_value as date_start, worker_node.title as worker_title ";
			$sql .= "from node ";
			$sql .= "left join field_data_field_sirius_worker on field_data_field_sirius_worker.entity_type = 'node' and field_data_field_sirius_worker.entity_id = node.nid ";
			$sql .= "left join field_data_field_sirius_date_start on field_data_field_sirius_date_start.entity_type = 'node' and field_data_field_sirius_date_start.entity_id = node.nid ";
			$sql .= "left join node worker_node on worker_node.nid = field_sirius_worker_target_id ";
			$sql .= "where node.type = 'sirius_payperiod' and node.nid in (:nids) ";
			$stmt = sirius_sql_query($sql, array(':nids' => $chunk));
			while ($hr = $stmt->fetchAssoc()) { $payperiods[$hr['nid']] = $hr; }
		}

		$result = $classified;
		$result['charges']['items'] = array();
		$result['adjustments']['items'] = array();
		$result['uploads'] = array();

		foreach (array('charges', 'adjustments') as $section) {
			foreach ($classified[$section]['items'] as $item) {
				$detail = array('worker_name' => '', 'worker_id' => '', 'period' => '', 'period_sort' => '', 'source' => '');
				$target = $section;
				$reference_nid = $item['ledger_reference'];

				if ($reference_nid && isset($payperiods[$reference_nid])) {
					$payperiod = $payperiods[$reference_nid];
					$worker_nid = $payperiod['worker_nid'];
					$year = (int) substr($payperiod['date_start'], 0, 4);
					$month = (int) substr($payperiod['date_start'], 5, 2);
					$upload = $this->smf_upload($employer_nid, $year, $month);

					$detail['period_sort'] = sprintf('%04d-%02d', $year, $month);
					$detail['period'] = date('F Y', mktime(12, 0, 0, $month, 15, $year));
					$detail['worker_name'] = $payperiod['worker_title'];

					// The correction file this worker appears in. For a change to an existing charge, the
					// latest one uploaded before the change was posted; otherwise the first one.
					$entered_ts = (!empty($item['ledger_json']['tracking']['ts']) ? $item['ledger_json']['tracking']['ts'] : $item['ledger_ts']);
					$correction = NULL;
					foreach ($upload['corrections'] as $record) {
						if (!isset($record['workers'][$worker_nid])) { continue; }
						if (!$correction) { $correction = $record; }
						else if ($section == 'adjustments' && $record['created'] <= $entered_ts) { $correction = $record; }
					}

					$in_main = ($upload['main'] && isset($upload['main']['workers'][$worker_nid]));
					if ($section == 'charges' && !$in_main && $correction) {
						// A worker first reported in a correction file is not part of the main upload.
						$target = 'adjustments';
					}

					if ($target == 'charges') {
						$uploaded = ($in_main ? $upload['main']['workers'][$worker_nid] : NULL);
						if ($upload['eup_nid']) { $result['uploads'][$detail['period_sort']] = array('eup_nid' => $upload['eup_nid'], 'period' => $detail['period']); }
					} else {
						$uploaded = ($correction ? $correction['workers'][$worker_nid] : ($in_main ? $upload['main']['workers'][$worker_nid] : NULL));
						if ($correction) {
							$path = 'node/' . $upload['eup_nid'] . '/sirius_smf_ehrs_wizard_correction/' . $correction['feed_nid'];
							$title = t('Correction file uploaded @date', array('@date' => $this->smf_date($correction['created'], 'm/d/Y g:i A')));
							$detail['source'] = (drupal_valid_path($path) ? l($title, $path) : $title);
						} else {
							$detail['source'] = t('Hours changed directly; no file');
						}
					}

					if ($uploaded) {
						$detail['worker_id'] = $uploaded['id'];
						if ($uploaded['name']) { $detail['worker_name'] = $uploaded['name']; }
					} else if (!empty($item['ledger_json']['worker']['ssn'])) {
						// No upload row for this worker. Fall back to the SSN on record, last four only.
						$detail['worker_id'] = $this->smf_mask_id($item['ledger_json']['worker']['ssn'], 'ssn');
					}
				} else {
					// Not from an hours upload at all: an adjustment or charge entered by the Fund.
					$target = 'adjustments';
					if ($reference_nid) {
						$path = 'node/' . $reference_nid;
						$title = ($item['reference_title'] ? $item['reference_title'] : t('Adjustment record'));
						$detail['source'] = (drupal_valid_path($path) ? l($title, $path) : check_plain($title));
					} else {
						$detail['source'] = t('Entered by the Fund');
					}
				}

				$item['smf_detail'] = $detail;
				$result[$target]['items'][] = $item;
			}
		}

		// Contributions in pay period, then worker name, order.
		usort($result['charges']['items'], function($a, $b) {
			$c = strcmp($a['smf_detail']['period_sort'], $b['smf_detail']['period_sort']);
			if ($c) { return $c; }
			return strcasecmp($a['smf_detail']['worker_name'], $b['smf_detail']['worker_name']);
		});

		foreach (array('charges', 'adjustments') as $section) {
			$total = 0;
			foreach ($result[$section]['items'] as $item) { $total += (float) $item['ledger_amount']; }
			$result[$section]['total'] = round($total, 2);
		}
		ksort($result['uploads']);

		return $result;
	}

	public function smf_date($ts, $format = 'm/d/Y') {
		$dt = new DateTime('@' . (int) $ts);
		$dt->setTimezone(new DateTimeZone($this->tz()));
		return $dt->format($format);
	}

	/**
	 * What to print for one entry. An interest or liquidated damages posting carries its own
	 * math, which is shown in place of the ledger memo.
	 */

	public function smf_describe($item, $section) {
		$json = $item['ledger_json'];
		if (($section != 'interest' && $section != 'ld') || empty($json['smf_assessment']['work_month'])) {
			return check_plain($item['ledger_memo']);
		}

		$assessment = $json['smf_assessment'];
		$work_month = DateTime::createFromFormat('!Y-m', $assessment['work_month']);
		$work_month = ($work_month ? $work_month->format('F Y') : $assessment['work_month']);
		$asof = DateTime::createFromFormat('!Y-m-d', $assessment['asof_date']);
		$asof = ($asof ? $asof->format('m/d/Y') : $assessment['asof_date']);

		$html = '<strong>' . t('@month contributions', array('@month' => $work_month)) . '</strong>';
		$html .= ', ' . t('assessed @date', array('@date' => $asof));

		if (!empty($json['adjustment'])) {
			// A re-run of an earlier period found a different amount, and posted the difference.
			$html .= '<br />' . t('Correction: the amount for this month was @was and is now @now.', array(
				'@was' => sirius_smf_assessment_money($json['adjustment']['prev_total']),
				'@now' => sirius_smf_assessment_money($json['adjustment']['new_total']),
			));
			$html .= '<br />' . t('Now calculated as: @calc', array('@calc' => $assessment['calc']));
		} else {
			$html .= '<br />' . check_plain($assessment['calc']);
		}
		return $html;
	}

	public function invoice_render($invoice, $render_options = array()) {
		// Only employer invoices use this layout.
		$participant_node = node_load($invoice['participant_nid']);
		if (!$participant_node || $participant_node->type != 'grievance_shop') {
			return parent::invoice_render($invoice, $render_options);
		}

		sirius_require('sirius_smf', 'sirius_smf.assessment.inc');
		drupal_add_css('sites/all/modules/_custom/sirius_ledger/css/invoice.css');

		$participant_nid = $invoice['participant_nid'];
		$account_nid = $invoice['account_nid'];
		$interval = $invoice['interval'];
		$balances = $invoice['balances'];

		$sections = $this->smf_sections();
		$classified = $this->smf_classify($invoice['items'] ? $invoice['items'] : array());
		$classified = $this->smf_member_detail($participant_nid, $classified);

		$amt_style = 'text-align: right; white-space: nowrap; padding-right: 24px;';
		$period = date('F Y', mktime(12, 0, 0, $interval['month'], 15, $interval['year']));

		$html = '<div class="sirius_ledger_invoice sirius_smf_invoice">';

		$header = $this->get_header($invoice);
		if (strlen($header) > 10) {
			$html .= '<div class="sirius_ledger_invoice_header">' . $header . '</div>' . '<hr>';
		}

		$html .= '<div class="sirius_ledger_invoice_body">';
		$html .= '<div class="sirius_ledger_invoice_title">';
		$html .= '<h1>' . check_plain($participant_node->title) . ' :: ' . check_plain(sirius_node_title($account_nid)) . ' :: ' . t('Invoice #') . $this->invoice_id($participant_nid, $interval) . '</h1>';
		$html .= sirius_fakerender_field('Invoice period:', $period);
		$html .= '</div>';

		//
		// Summary: how the balance due is made up.
		//

		$rows = array();
		$rows[] = array(
			t('Balance brought forward from before @period', array('@period' => $period)),
			array('data' => sirius_smf_assessment_money($balances['balance_in']), 'style' => $amt_style),
		);
		foreach ($sections as $section => $info) {
			$rows[] = array(
				$info['title'],
				array('data' => sirius_smf_assessment_money($classified[$section]['total']), 'style' => $amt_style),
			);
		}
		$rows[] = array(
			'<strong>' . t('Balance due') . '</strong>',
			array('data' => '<strong>' . sirius_smf_assessment_money($balances['balance_out']) . '</strong>', 'style' => $amt_style),
		);

		$html .= '<h2>' . t('Summary') . '</h2>';
		$html .= theme('table', array(
			'header' => array(t('Item'), array('data' => t('Amount'), 'style' => $amt_style)),
			'rows' => $rows,
			'attributes' => array('class' => array('sirius_data_table')),
		));
		if ($balances['balance_out'] < 0) {
			$html .= '<p>' . t('This account is in credit. No payment is due.') . '</p>';
		}

		//
		// Detail: each section with its entries.
		//

		foreach ($sections as $section => $info) {
			$items = $classified[$section]['items'];
			if (!$items && empty($info['empty'])) { continue; }

			$html .= '<h2>' . $info['title'] . '</h2>';
			if (!empty($info['note'])) { $html .= '<p>' . $info['note'] . '</p>'; }
			if (!$items) {
				$html .= '<p>' . $info['empty'] . '</p>';
				continue;
			}

			// Contributions: which upload(s) these rows came from.
			if ($section == 'charges' && $classified['uploads']) {
				$links = array();
				foreach ($classified['uploads'] as $upload) {
					$path = 'node/' . $upload['eup_nid'] . '/sirius_smf_ehrs_wizard';
					$title = t('Hours upload for @period', array('@period' => $upload['period']));
					$links[] = (drupal_valid_path($path) ? l($title, $path) : $title);
				}
				$html .= '<p>' . t('Source:') . ' ' . join(', ', $links) . '</p>';
			}

			$with_members = ($section == 'charges' || $section == 'adjustments');
			$with_date = ($section != 'charges');
			$with_source = ($section == 'adjustments');

			$header = array();
			if ($with_date) { $header[] = array('data' => t('Date'), 'style' => 'width: 100px;'); }
			if ($with_members) {
				$header[] = t('Worker');
				$header[] = array('data' => t('Worker ID'), 'style' => 'width: 120px;');
				$header[] = array('data' => t('Pay period'), 'style' => 'width: 130px;');
			}
			$header[] = t('Description');
			if ($with_source) { $header[] = t('Source'); }
			$header[] = array('data' => t('Amount'), 'style' => $amt_style . ' width: 150px;');

			$rows = array();
			foreach ($items as $item) {
				$row = array();
				if ($with_date) { $row[] = array('data' => $this->smf_date($item['ledger_ts']), 'style' => 'white-space: nowrap;'); }
				if ($with_members) {
					$row[] = check_plain($item['smf_detail']['worker_name']);
					$row[] = array('data' => check_plain($item['smf_detail']['worker_id']), 'style' => 'white-space: nowrap;');
					$row[] = array('data' => check_plain($item['smf_detail']['period']), 'style' => 'white-space: nowrap;');
				}
				$row[] = $this->smf_describe($item, $section);
				if ($with_source) { $row[] = $item['smf_detail']['source']; }
				$row[] = array('data' => sirius_smf_assessment_money($item['ledger_amount']), 'style' => $amt_style);
				$rows[] = $row;
			}

			$row = array();
			$row[] = array(
				'data' => '<strong>' . t('Total: @title', array('@title' => drupal_strtolower($info['title']))) . ($section == 'charges' ? ' (' . format_plural(count($items), '1 row', '@count rows') . ')' : '') . '</strong>',
				'colspan' => count($header) - 1,
			);
			$row[] = array('data' => '<strong>' . sirius_smf_assessment_money($classified[$section]['total']) . '</strong>', 'style' => $amt_style);
			$rows[] = $row;

			$html .= theme('table', array(
				'header' => $header,
				'rows' => $rows,
				'attributes' => array('class' => array('sirius_data_table')),
			));
		}

		$html .= '<br />';
		$html .= sirius_fakerender_field('Total Due:', '<strong>' . sirius_smf_assessment_money($balances['balance_out']) . '</strong>');

		// Pending payments, as on the standard invoice.
		if (!$render_options['hide_pending_payments']) {
			$params = array();
			$params['account_nid'] = $account_nid;
			$params['payer_nid'] = $participant_nid;
			$params['payment_status'] = 'Pending';
			$payments = sirius_ledger_payments_search($params);
			if ($payments) {
				$options = array();
				$options['hide_account'] = TRUE;
				$options['hide_tools'] = TRUE;
				$options['hide_allocated'] = TRUE;
				$html .= '<p>' . t('The following payments are pending and have not yet cleared. They are not included in the amounts above.') . '</p>';
				$html .= sirius_ledger_payments_render($payments, $options);
			}
		}

		$html .= '</div>';

		global $user;
		$html .= '<div class="sirius_printonly sirius_invoice_printby">';
		$html .= "Printed by: " . check_plain($user->name) . " &lt;" . check_plain($user->mail) . '&gt;';
		$html .= ' ' . date('r');
		$html .= '</div>';

		$footer = $this->get_footer($invoice);
		if (strlen($footer) > 10) {
			$html .= '<hr>' . '<div class="sirius_ledger_invoice_footer">' . $footer . '</div>';
		}

		$html .= '</div>';
		return $html;
	}
}
