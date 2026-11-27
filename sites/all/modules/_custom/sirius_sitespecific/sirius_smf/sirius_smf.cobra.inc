<?php

class Sirius_Smf_Cobra extends Sirius_Singleton {
	public function rate_from_worker($worker_node) {
		if (!$worker_node) {
			$msg = "No worker.";
			sirius_minilog($msg, 'error'); return array('success' => FALSE, 'msg' => $msg);
		}

		sirius_minilog("Computing COBRA rate for " . $worker_node->title . ' (' . $worker_node->nid . ')');
		$election_node = sirius_trust_worker_election($worker_node);
		if (!$election_node) {
			$msg = "No election found.";
			sirius_minilog($msg, 'error'); return array('success' => FALSE, 'msg' => $msg);
		}

		return $this->rate_from_election($election_node);
	}

	public function dependents_from_worker($worker_node) {
		if (!$worker_node) {
			$msg = "No worker.";
			sirius_minilog($msg, 'error'); return array('success' => FALSE, 'msg' => $msg);
		}

		sirius_minilog("Computing COBRA dependents for " . $worker_node->title . ' (' . $worker_node->nid . ')');
		$election_node = sirius_trust_worker_election($worker_node);
		if (!$election_node) {
			$msg = "No election found.";
			sirius_minilog($msg, 'error'); return array('success' => FALSE, 'msg' => $msg);
		}

		$dependents = array();
		$relationship_nids = sirius_fieldvals($election_node, 'field_sirius_contact_relations', 'target_id');
		foreach ($relationship_nids as $relationship_nid) {
			$relationship_node = node_load($relationship_nid);
			$dependent_contact_nid = $relationship_node->field_sirius_contact_alt['und'][0]['target_id'];
			$dependent_worker_nid = sirius_worker_get_by_contact_nid($dependent_contact_nid, TRUE);
			$dependents[$dependent_worker_nid] = sirius_node_title($dependent_worker_nid);
		}

		return array('success' => TRUE, 'dependents' => $dependents);
	}

	public function rate_from_election($election_node) {
		sirius_minilog("Computing cobra rate for " . $election_node->title . ' (' . $election_node->nid . ')');

		// Get the "Tier" (Single, Single+1, Family)
		$relationship_nids = sirius_fieldvals($election_node, 'field_sirius_contact_relations', 'target_id');
		$relationship_count = count($relationship_nids);
		if ($relationship_count == 0) {
			$tier = 'Single';
		} else if ($relationship_count == 1) {
			$tier = 'Single+1';
		} else {
			$tier = 'Family';
		}
		sirius_minilog("Found $relationship_count relationships; using tier $tier.");

		// Get the benefits
		$benefit_nids = sirius_fieldvals($election_node, 'field_sirius_trust_benefits', 'target_id');
		$medical = $dental = '';
		foreach ($benefit_nids as $benefit_nid) {
			$benefit_node = node_load($benefit_nid);
			$benefit_type_tid = $benefit_node->field_sirius_trust_benefit_type['und'][0]['tid'];
			$benefit_type_term = taxonomy_term_load($benefit_type_tid);

			sirius_minilog("Checking benefit: " . $benefit_node->title);

			// @todo: Really need to standardize benefit types
			if (preg_match('/medical/i', $benefit_type_term->name)) {
				if ($medical) {
					$msg = "Found two medical benefits.";
					sirius_minilog($msg, 'error'); return array('success' => FALSE, 'msg' => $msg);
				}
				$medical = $benefit_node->field_sirius_id['und'][0]['value'];
				if (!$medical) {
					$msg = "Benefit has no value in the 'ID' field. Can't compute the rate.";
					sirius_minilog($msg, 'error'); return array('success' => FALSE, 'msg' => $msg);
				}
				if (!in_array($medical, array('K', 'H', 'M'))) {
					$msg = "Don't know how to compute the COBRA rate for benefit with ID $medical.";
					sirius_minilog($msg, 'error'); return array('success' => FALSE, 'msg' => $msg);
				}
				sirius_minilog("... Found medical benefit: $medical");
			} else if (preg_match('/dental/i', $benefit_type_term->name)) {
				if ($dental) {
					$msg = "Found two dental benefits.";
					sirius_minilog($msg, 'error'); return array('success' => FALSE, 'msg' => $msg);
				}
				$dental = $benefit_node->field_sirius_id['und'][0]['value'];
				if (!$dental) {
					$msg = "Benefit has no value in the 'ID' field. Can't compute the rate.";
					sirius_minilog($msg, 'error'); return array('success' => FALSE, 'msg' => $msg);
				}
				if (!in_array($dental, array('L', 'D', 'LADC'))) {
					$msg = "Don't know how to compute the COBRA rate for benefit with ID $dental.";
					sirius_minilog($msg, 'error'); return array('success' => FALSE, 'msg' => $msg);
				}
				sirius_minilog("... Found dental benefit: $dental");
			} else {
				sirius_minilog("... Benefit is not a medical or dental benefit. Skipping.");
				continue; 
			}
		}

		$rates = array();
		$rates['K']['']['Single'] = 872.65;
		$rates['K']['L']['Single'] = 895.05;
		$rates['K']['D']['Single'] = 946.93;
		$rates['K']['LADC']['Single'] = 946.93;
		$rates['H']['']['Single'] = 560.37;
		$rates['H']['L']['Single'] = 582.77;
		$rates['H']['D']['Single'] = 634.65;
		$rates['H']['LADC']['Single'] = 624.82;
		$rates['M']['']['Single'] = 267.35;
		$rates['M']['L']['Single'] = 289.75;
		$rates['M']['D']['Single'] = 341.63;
		$rates['M']['LADC']['Single'] = 331.80;
		$rates['K']['']['Single+1'] = 1732.21;
		$rates['K']['L']['Single+1'] = 1755.66;
		$rates['K']['D']['Single+1'] = 1807.54;
		$rates['K']['LADC']['Single+1'] = 1807.54;
		$rates['H']['']['Single+1'] = 1179.02;
		$rates['H']['L']['Single+1'] = 1202.47;
		$rates['H']['D']['Single+1'] = 1254.35;
		$rates['H']['LADC']['Single+1'] = 1244.52;
		$rates['M']['']['Single+1'] = 447.37;
		$rates['M']['L']['Single+1'] = 470.82;
		$rates['M']['D']['Single+1'] = 522.7;
		$rates['M']['LADC']['Single+1'] = 512.87;
		$rates['K']['']['Family'] = 2443.06;
		$rates['K']['L']['Family'] = 2467.79;
		$rates['K']['D']['Family'] = 2519.68;
		$rates['K']['LADC']['Family'] = 2519.68;
		$rates['H']['']['Family'] = 1616.42;
		$rates['H']['L']['Family'] = 1641.16;
		$rates['H']['D']['Family'] = 1693.04;
		$rates['H']['LADC']['Family'] = 1683.21;
		$rates['M']['']['Family'] = 593.95;
		$rates['M']['L']['Family'] = 618.69;
		$rates['M']['D']['Family'] = 670.57;
		$rates['M']['LADC']['Family'] = 660.74;

		$rate = $rates[$medical][$dental][$tier];
		if (!$rate) { 
			$msg = "Rate not found for medical = $medical, dental = $dental, tier = $tier";
			sirius_minilog($msg, 'error'); return array('success' => FALSE, 'msg' => $msg);
		}

		sirius_minilog("Found rate for medical = $medical, dental = $dental, tier = $tier, rate = \$" . number_format($rate, 2));
		return array('success' => TRUE, 'rate' => $rate);
	}

	public function tokens($type, $tokens, array $data = array(), array $options = array()) {
		// Only type smf
	  if ($type != 'smf') { return array(); }

	  $replacements = array();
    foreach ($tokens as $name => $original) {
    	if (!preg_match('/^cobra\:/', $name)) { continue; }

      if ($name == 'cobra:rate') {
        $result = $this->rate_from_worker($data['worker_node']);
        if ($result['success']) {
          $replacements[$original] = '$' . number_format($result['rate'], 2);
        } else {
          sirius_token_failures_set($original, $result['msg']);
        }
      }

			if ($name == 'cobra:dependents') {
      	$result = $this->dependents_from_worker($data['worker_node']);
      	if ($result['success']) {
      		$replacements[$original] = join(', ', $result['dependents']);
      	} else {
          sirius_token_failures_set($original, $result['msg']);
      	}
      }
    }

	  return $replacements;
	}
}

