<?php

sirius_require('sirius', 'Sirius/Batchrunner.inc');
sirius_require('sirius', 'Sirius/Batchrunner_Node.inc');

// drush --user=1 php-eval "sirius_require('sirius_smf', 'sirius_smf.oneoff_omada.inc'); Sirius_Smf_Batchrunner_Oneoff_Omada::getInstance()->cl('test');"

class Sirius_Smf_Batchrunner_Oneoff_Omada extends Sirius_Batchrunner_Node {
	public $type = 'smf_oneoff_omada';
	public $name = 'Sirius_Smf_Oneoff_Omada';

	public function content_type_impl(&$context = array()) {
		return 'sirius_trust_worker_election';
	}

	public function process_record_impl($election_node, &$context = array()) {
		if ($election_node->field_sirius_active['und'][0]['value'] != 'Yes') {
			sirius_minilog("Election is not active.");
			return array('success' => TRUE);
		}

		$lookups = &drupal_static(__FUNCTION__);
		if (!isset($lookups['omada'])) {
			$lookups['omada'] = sirius_find_nid_by_id('OMADA', 'sirius_trust_benefit');
		}
		if (!$lookups['omada']) {
			return array('success' => FALSE, 'msg' => 'No benefit with ID "OMADA".');
		}

		$probe = sirius_fieldvals($election_node, 'field_sirius_trust_benefits', 'target_id');

		if (in_array($lookups['omada'], $probe)) {
			sirius_minilog("Election already has omada.");
			return array('success' => TRUE);
		}

		$probe[] = $lookups['omada'];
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
}
