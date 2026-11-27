<?php

sirius_require('sirius', 'Sirius/Batchrunner.inc');
sirius_require('sirius', 'Sirius/Batchrunner_Node.inc');

// drush --user=1 php-eval "sirius_require('sirius_smf', 'sirius_smf.oneoff_election_approve.inc'); Sirius_Smf_Batchrunner_Oneoff_Election_Approve::getInstance()->cl('test');"

class Sirius_Smf_Batchrunner_Oneoff_Election_Approve extends Sirius_Batchrunner_Node {
	public $type = 'smf_oneoff_election_approve';
	public $name = 'Sirius_Smf_Oneoff_Election_Approve';

	public function all_election_nids() {
		$params = array();
		$params['status'] = 'approved';
		$params['limit'] = 1000000;
		$result = array_keys(sirius_trust_election_wizard_search($params));
		sort($result);
		print_r($result);
		return $result;
	}

	public function get_next_batch(&$context = array()) {
		$batch_size = $this->batch_size($context);
		$last_pk = $this->last_pk($context);
		$all_election_nids = $this->all_election_nids();

		print_r($all_election_nids);

		$pks = array();
		$count = 0;
		foreach ($all_election_nids as $election_nid) {
			if ($election_nid < $last_pk) { continue; }
			$pks[] = $election_nid;
			++$count;
			if ($count >= $batch_size) { break; }
		}

		return $pks;
	}

	public function grand_total_pending(&$context = array()) {
		$all_election_nids = $this->all_election_nids();
		$last_pk = $this->last_pk($context);

		foreach ($all_election_nids as $election_nid) {
			if ($election_nid < $last_pk) { continue; }
			++$count;
		}

		return $count;
	}

	public function content_type_impl(&$context = array()) {
		return 'sirius_log';
	}

	public function process_record_impl($wizard_node, &$context = array()) {
		sirius_minilog("Here with " . $wizard_node->title);
		return;
		$lookups = &drupal_static(__FUNCTION__);
		if (!isset($lookups['add'])) {
			$lookups['add'] = sirius_find_nid_by_id('ADD', 'sirius_trust_benefit');
			$lookups['2'] = sirius_find_nid_by_id('2', 'sirius_trust_benefit');
		}
		if (!$lookups['add'] || !$lookups['2']) {
			sirius_minilog("Didn't find benefit NID for [ADD] or [2]", 'error');
			return;
		}

		$election_node = sirius_trust_worker_election($worker_node);
		if (!$election_node) {
			sirius_minilog("No currently active election found. Skipping.");
			return array('success' => TRUE);
		}

		$probe = sirius_fieldvals($election_node, 'field_sirius_trust_benefits', 'target_id');

		if (in_array($lookups['add'], $probe) && in_array($lookups['2'], $probe)) {
			sirius_minilog("Worker had both benefits previously.");
			return array('success' => TRUE);
		}

		$probe[] = $lookups['add'];
		$probe[] = $lookups['2'];
		$probe = array_unique($probe);

		$newval = array();
		foreach ($probe as $nid) { $newval[] = array('target_id' => $nid); }
		$election_node->field_sirius_trust_benefits['und'] = $newval;

		$mode = $this->mode($context);
		if ($mode != 'live') {
			sirius_minilog("(Skipping save because mode = $mode)");
			return array('success' => TRUE);
		}

		node_save($election_node);
		sirius_minilog("*** Election saved: " . $election_node->title . ' (' . $election_node->nid . ')');
	}

	public function worker_nids() {
		sirius_require('sirius_smf', 'sirius_smf.oneoff_election_add.nids.inc');
		$nids = sirius_smf_oneoff_election_add_nids();
		sort($nids);
		return $nids;
	}
}
