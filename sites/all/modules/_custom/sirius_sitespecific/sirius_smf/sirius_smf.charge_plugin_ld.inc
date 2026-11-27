<?php

class Sirius_Smf_Charge_Plugin_LD extends Sirius_Smf_Charge_Plugin_Assessment {
	public $type = 'smf_ld';
	public $name = 'SMF LD';
	public $description = 'Generate liquidated damages charges';
	public $ledger_key_prefix = 'LD';
	public $memo_label = 'Penalty';
	public $rate_kind = 'ld';

	public function charge(&$context, $mode = 'test') {
		$periods = $this->assess($context, $mode);
		if (!$periods['success'] || !empty($periods['skipped'])) { return $periods; }

		// Payments apply to the oldest balance of any type, so the penalty base is the work
		// month's net charges, capped at the total still outstanding.
		$month_net = $periods['buckets']['month_net'];
		$total_outstanding = $periods['buckets']['total'];
		$base = min($month_net, $total_outstanding);
		sirius_minilog("Using base = min(month_net, total_outstanding) = min($month_net, $total_outstanding) = $base");

		$rate = $periods['rate']; // from the dated rate history
		if ($base <= 0) {
			sirius_minilog("Base is zero or negative. No penalty.");
			$amt = 0;
			$calc = "no unpaid charges for the month (month charges " . number_format($month_net, 2) . ", outstanding " . number_format($total_outstanding, 2) . ")";
		} else {
			$amt = $this->round_cents($rate * $base);
			$calc = "$periods[rate_pct]% x " . number_format($base, 2) . ", the lesser of month charges " . number_format($month_net, 2) . " and outstanding " . number_format($total_outstanding, 2);
			sirius_minilog("Charging penalty: $amt ($periods[rate_pct]% effective $periods[rate_effective])");
		}

		return $this->post($context, $mode, $periods, $amt, $calc);
	}
}
