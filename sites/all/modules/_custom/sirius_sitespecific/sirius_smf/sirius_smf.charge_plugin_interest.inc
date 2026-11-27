<?php

class Sirius_Smf_Charge_Plugin_Interest extends Sirius_Smf_Charge_Plugin_Assessment {
	public $type = 'smf_interest';
	public $name = 'SMF Interest';
	public $description = 'Generate interest charges';
	public $ledger_key_prefix = 'INTEREST';
	public $memo_label = 'Interest';
	public $rate_kind = 'interest';

	public function charge(&$context, $mode = 'test') {
		$periods = $this->assess($context, $mode);
		if (!$periods['success'] || !empty($periods['skipped'])) { return $periods; }

		// Interest is charged on everything outstanding, including unpaid penalties and interest.
		$total = $periods['buckets']['total'];

		$rate = $periods['rate']; // per month, as applied, from the dated rate history
		if ($total <= 0) {
			sirius_minilog("Total is zero or negative. No interest.");
			$amt = 0;
			$calc = "nothing outstanding (total " . number_format($total, 2) . ")";
		} else {
			$amt = $this->round_cents($rate * $total);
			$calc = "$periods[rate_pct]% x " . number_format($total, 2) . " outstanding";
			sirius_minilog("Charging interest: $amt ($periods[rate_pct]% effective $periods[rate_effective])");
		}

		return $this->post($context, $mode, $periods, $amt, $calc);
	}
}
