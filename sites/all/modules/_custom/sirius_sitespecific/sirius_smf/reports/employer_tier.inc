<?php

/**
 * Employer Tier (v4.7)
 *
 * Coverage, tier and hours counts by report month, either one fund-wide row per
 * month (All employers) or one row per employer per month (By employer). The
 * columns, their order and their definitions are those of the ad hoc query
 * employer_tier_v4_7.sql, signed off by the fund's consultants (Rael-Letson) on
 * 2026-12-14. Their cost calculator reads columns by header, so do not rename
 * or reorder columns without telling them.
 *
 * Months
 *   - The range is chosen in REPORT months. Report month = work month + 3: the
 *     hours are those worked in the work month, the coverage is what is in force
 *     on the 15th of the report month (local midnight, America/Los_Angeles,
 *     compared in UTC).
 *   - FLOOR: no report month before 2025-08 (work month 2025-05). Earlier months
 *     come from the prior TPA's (BPA's) report. Sirius cannot recalculate
 *     eligibility for them: AD&D records before the transition exist only for
 *     enrolled workers, and the old eligibility / hour-buildup rules are not in
 *     Sirius. Decided with the fund 2026-12-14. The floor is enforced in the
 *     month list, in form_validate() and again in pks().
 *
 * Definitions (all headcounts on the 15th of the report month)
 *   - Coverage comes from worker-benefit records (WMBs), never elections. A WMB is
 *     in force when start <= the 15th and (no end or end >= the 15th); election
 *     stubs (start = end = the 1st) never qualify.
 *   - Plan and coverage columns count the worker's OWN coverage only (subscriber
 *     is the worker, or empty). Dependents are counted under their subscriber in
 *     the tier columns (T1 = subscriber alone, T2 = 2 covered lives, T3 = 3+).
 *     AD&D is always treated as own.
 *   - ELIGIBLES = AD&D (benefit 13226276) in force. AD&D is granted only when the
 *     worker has met buildup and the monthly threshold.
 *   - NON ELIG = hours of any type and no AD&D in force.
 *   - Headcounts are weighted by the worker's share of hours at the employer in
 *     the work month (MULTIPLIER, rounded to 2 places), so a worker split across
 *     employers adds up to 1 fund-wide. Hours are never weighted.
 *   - Employer-funded (included) hours exclude these hour types: No Charge 1682,
 *     Disability 1632, Initial Eligibility 1691, COBRA 1636, ECHP purchased 1701.
 *     HOURS, NON ELIG HRS, EL HRS and the HRS PER ratios use included hours only.
 *   - No employers are excluded.
 *
 * Fixed settings of the v4.7 query (its toggles are not parameters here):
 *   @headcount_mode 'A', @er_split_mode 'keep', @non_elig_basis 'all',
 *   @subscriber_only 1, @covered_def 'med_or_dental', no employer exclusions.
 *
 * pks():   the selected report months, newest first, one month per chunk.
 * batch(): one aggregate query per month (the v4.7 query restricted to that
 *          month). The aggregation is done in SQL on purpose: a per-worker PHP
 *          port would have to reproduce the weighting and the rounding exactly,
 *          and the SQL is the version that was reviewed and signed off.
 */

class Sirius_Smf_Report_Employer_Tier extends Report_Cache_Report_Generator {
  public $type = 'sirius-smf-employer-tier-v4';

  // First report month this report may produce. See the header.
  const FLOOR = '2025-08';

  // Hour types that are not employer-funded (excluded from HOURS and the ratios).
  // 1682 No Charge, 1632 Disability, 1691 Initial Eligibility, 1636 COBRA, 1701 ECHP purchased.
  const EXCLUDED_HOUR_TYPES = '1682,1632,1691,1636,1701';

  public function info($result = array()) {
    $result = array(
      'name' => t('Employer Tier (v4.7)'),
      'description' => t('Coverage, tier and hours counts by report month, fund-wide or by employer. Report months from August 2025.'),
      'access' => 'sirius trust staff',
      'preview' => array(
        'default_display_fields' => array(
          'Employer',
          'Employer ID',
          'REPORT MONTH',
          'WORK MONTH',
          'MEDICAL',
          'ELIGIBLES',
          'NON ELIG',
          'REPORTED EMPLOYEES',
          'HRS EMPLOYER-FUNDED (INCLUDED)',
        ),
        'preview_links' => FALSE,
      ),
      'dashboard' => TRUE,
      'module' => 'sirius_smf',
      'file' => 'reports/employer_tier.inc',
      'row_encoding' => 'json',
    );

    return parent::info($result);
  }

  /**
   * Column names are the v4.7 headers, used as both key and label so the CSV
   * header matches the signed-off layout exactly.
   */
  public function fields() {
    $fields = array(
      'Employer', 'Employer ID', 'Industry', 'REPORT MONTH', 'WORK MONTH',
      'HN', 'HN T1', 'HN T2', 'HN T3',
      'KP', 'KP T1', 'KP T2', 'KP T3',
      'MLK', 'MLK T1', 'MLK T2', 'MLK T3',
      'VSP', 'VSP T1', 'VSP T2', 'VSP T3',
      'DD', 'UC-Liberty', 'LADC',
      'NOT COVERED', 'REPORTED EMPLOYEE COVERED AS DEPENDENT',
      'HOURS', 'NON ELIG', 'NON ELIG HRS', 'EL HRS',
      'DENTAL ONLY (NO MEDICAL)', 'MEDICAL', 'DENTAL', 'AD&D',
      'ELIGIBLES', 'ELIGIBLES W/ PAID HRS', 'HRS PER ELIGIBLE',
      'COVERED', 'COVERED W/ PAID HRS', 'HRS PER COVERED',
      'REPORTED EMPLOYEES', 'HRS PER REPORTED EMPLOYEE',
      'HRS ALL TYPES', 'HRS EMPLOYER-FUNDED (INCLUDED)', 'HRS NON-EMPLOYER-FUNDED (EXCLUDED)',
      'HRS ACTIVE', 'HRS FMLA', 'HRS LOA', 'HRS MILITARY', 'HRS TERMINATED', 'HRS DECEASED',
      'HRS NO CHARGE', 'HRS DISABILITY', 'HRS INITIAL ELIG', 'HRS COBRA', 'HRS ECHP PURCHASED',
      'HRS OTHER/UNTYPED',
      'COVERED W/ ONLY EXCL HRS',
      'COVERED W/ ACTIVE HRS', 'COVERED W/ FMLA HRS', 'COVERED W/ LOA HRS', 'COVERED W/ MILITARY HRS',
      'COVERED W/ TERMINATED HRS', 'COVERED W/ DECEASED HRS', 'COVERED W/ NO CHARGE HRS',
      'COVERED W/ DISABILITY HRS', 'COVERED W/ INITIAL ELIG HRS', 'COVERED W/ COBRA HRS',
      'COVERED W/ ECHP PURCHASED HRS',
      'PEOPLE WHO BOUGHT HOURS', 'OF WHOM COVERED',
    );
    return array_combine($fields, $fields);
  }

  public function preview_links($row) {
    return array();
  }

  public function form() {
    $options = $this->month_options();
    $last = $this->current_month();
    $default_start = date('Y-m', strtotime($last . '-01 -11 months'));
    if (strcmp($default_start, self::FLOOR) < 0) { $default_start = self::FLOOR; }

    $form['grain'] = array(
      '#type' => 'select',
      '#title' => t('Output'),
      '#options' => array(
        'month' => t('All employers (one row per report month)'),
        'employer' => t('By employer (one row per employer per report month)'),
      ),
      '#default_value' => 'month',
      '#required' => TRUE,
    );

    $form['start_month'] = array(
      '#type' => 'select',
      '#title' => t('From Report Month'),
      '#options' => $options,
      '#default_value' => $default_start,
      '#required' => TRUE,
    );

    $form['end_month'] = array(
      '#type' => 'select',
      '#title' => t('To Report Month'),
      '#description' => t('Report month = work month + 3. Report months before August 2025 are not available: use the prior administrator\'s (BPA) report for those months.'),
      '#options' => $options,
      '#default_value' => $last,
      '#required' => TRUE,
    );

    return $form;
  }

  /** 'YYYY-MM' => 'Month YYYY', from FLOOR through this month. Nothing earlier can be picked. */
  public function month_options() {
    $options = array();
    $ts = strtotime(self::FLOOR . '-01');
    $last = strtotime($this->current_month() . '-01');
    while ($ts <= $last) {
      $options[date('Y-m', $ts)] = date('F Y', $ts);
      $ts = strtotime('+1 month', $ts);
    }
    return $options;
  }

  protected function current_month() {
    return date('Y-m');
  }

  public function form_validate($form, &$form_state) {
    $parameters = $form_state['values']['parameters'];
    $grain = isset($parameters['grain']) ? $parameters['grain'] : '';
    $start = isset($parameters['start_month']) ? $parameters['start_month'] : '';
    $end = isset($parameters['end_month']) ? $parameters['end_month'] : '';

    if (!in_array($grain, array('month', 'employer'), TRUE)) {
      form_set_error("parameters][grain", 'Please select an output.');
    }
    if (!preg_match('/^\d{4}-\d{2}$/', $start)) {
      form_set_error("parameters][start_month", 'Please select a from report month.');
      return;
    }
    if (!preg_match('/^\d{4}-\d{2}$/', $end)) {
      form_set_error("parameters][end_month", 'Please select a to report month.');
      return;
    }
    if (strcmp($start, self::FLOOR) < 0) {
      form_set_error("parameters][start_month", 'Report months before August 2025 are not available from Sirius. Use the prior administrator\'s (BPA) report for those months.');
    }
    if (strcmp($end, $start) < 0) {
      form_set_error("parameters][end_month", 'To report month cannot be before from report month.');
    }
    if (strcmp($end, $this->current_month()) > 0) {
      form_set_error("parameters][end_month", 'To report month cannot be after this month.');
    }
  }

  public function render_parameters($parameters) {
    $parameters = $parameters['parameters'];

    return sirius_jsonfield_util_render_all_values_new(
      $this->form(),
      $parameters,
      array(
        'skip_empty' => TRUE,
        'no_fieldsets' => TRUE,
      )
    );
  }

  /**
   * The selected report months, newest first. One month per chunk: each month
   * is a single aggregate query in batch().
   */
  public function pks(&$form_state) {
    $parameters = $form_state['values']['parameters'];
    $start = $parameters['start_month'];
    $end = $parameters['end_month'];

    // Floor enforced here too, in case a run is started without the form.
    if (!preg_match('/^\d{4}-\d{2}$/', $start) || !preg_match('/^\d{4}-\d{2}$/', $end) || strcmp($start, self::FLOOR) < 0) {
      drupal_set_message('Employer Tier: report months before August 2025 are not available from Sirius.', 'error');
      return array();
    }

    $months = array();
    $ts = strtotime($end . '-01');
    $first = strtotime($start . '-01');
    while ($ts >= $first) {
      $months[] = date('Y-m', $ts);
      $ts = strtotime('-1 month', $ts);
    }

    return array_chunk($months, 1);
  }

  public function batch($pks, $values, &$context) {
    $parameters = $values['parameters'];
    $grain = ($parameters['grain'] == 'employer') ? 'employer' : 'month';

    $rows = array();
    foreach ($pks as $report_ym) {
      if (strcmp($report_ym, self::FLOOR) < 0) { continue; }

      $stmt = sirius_sql_query($this->month_sql($grain), $this->month_args($report_ym));
      if (!$stmt) { continue; }

      while ($hr = $stmt->fetchAssoc()) {
        $key = $report_ym . '|' . $hr['employer_nid'];
        unset($hr['employer_nid']);
        $rows[$key] = $hr;
      }
    }

    return array('is_multiple' => TRUE, 'rows' => $rows);
  }

  /**
   * Placeholder values for one report month. Each placeholder appears once in
   * the SQL; everything else reads them through the `mo` CTE.
   */
  protected function month_args($report_ym) {
    // Coverage date: the 15th at local midnight, expressed in UTC (the date
    // fields are stored in UTC).
    $local = new DateTime($report_ym . '-15 00:00:00', new DateTimeZone('America/Los_Angeles'));
    $local->setTimezone(new DateTimeZone('UTC'));

    $work_ts = strtotime($report_ym . '-01 -3 months');

    return array(
      ':report_ym' => $report_ym,
      ':cov_ts' => $local->format('Y-m-d H:i:s'),
      ':work_year' => intval(date('Y', $work_ts)),
      ':work_month' => intval(date('n', $work_ts)),
      ':work_ym' => date('Y-m', $work_ts),
    );
  }

  /**
   * The v4.7 query for a single report month, with its toggles fixed at the
   * signed-off values. Every non-aggregated output is wrapped in MAX() so the
   * query is valid under ONLY_FULL_GROUP_BY.
   */
  protected function month_sql($grain) {
    $x = self::EXCLUDED_HOUR_TYPES;
    $by_employer = ($grain == 'employer');

    $sql = "with mo as ( ";
    $sql .= "  select :report_ym as report_ym, cast(:cov_ts as datetime) as ts, ";
    $sql .= "         :work_year as work_year, :work_month as work_month, :work_ym as work_ym ";
    $sql .= "), ";

    // Per worker / employer in the work month: all hours, included hours, hours by type.
    $sql .= "emp_hours as ( ";
    $sql .= "  select hc.worker_nid, hc.employer_nid, ";
    $sql .= "         sum(hc.hours) as emp_all, ";
    $sql .= "         sum(case when hc.hours_type_tid is null or hc.hours_type_tid not in ($x) then hc.hours else 0 end) as emp_kept, ";
    foreach (array(1544, 1633, 1634, 1635, 1637, 1662, 1682, 1632, 1691, 1636) as $tid) {
      $sql .= "         sum(case when hc.hours_type_tid = $tid then hc.hours else 0 end) as t$tid, ";
    }
    $sql .= "         sum(case when hc.hours_type_tid = 1701 then hc.hours else 0 end) as t1701 ";
    $sql .= "  from sirius_hours_cache hc ";
    $sql .= "  join mo on hc.year = mo.work_year and hc.month = mo.work_month ";
    $sql .= "  group by hc.worker_nid, hc.employer_nid ";
    $sql .= "), ";

    // Rounding as in v4.7; the employer split uses all hours (headcount mode A).
    $sql .= "pk as ( ";
    $sql .= "  select worker_nid, employer_nid, ";
    $sql .= "         round(emp_all,2) as employer_hours_all, round(emp_kept,2) as employer_hours, ";
    foreach (array(1544, 1633, 1634, 1635, 1637, 1662, 1682, 1632, 1691, 1636, 1701) as $tid) {
      $sql .= "         round(t$tid,2) as t$tid, ";
    }
    $sql .= "         round(sum(emp_all) over (partition by worker_nid),2) as total_hours_basis ";
    $sql .= "  from emp_hours ";
    $sql .= "), ";

    // WMBs of the reported benefit groups in force on the 15th.
    $sql .= "active as ( ";
    $sql .= "  select w.field_sirius_worker_target_id as worker_nid, ";
    $sql .= "         sub.field_sirius_trust_subscriber_target_id as subscriber_nid, ";
    $sql .= "         case tb.field_sirius_trust_benefit_target_id ";
    $sql .= "           when 2457510 then 'HN' ";
    $sql .= "           when 2457502 then 'KP' when 8871542 then 'KP' ";
    $sql .= "           when 2457506 then 'MLK' ";
    $sql .= "           when 2457519 then 'VSP' when 13226808 then 'VSP' ";
    $sql .= "           when 2457515 then 'DD' ";
    $sql .= "           when 3113314 then 'LIB' ";
    $sql .= "           when 13226275 then 'LADC' ";
    $sql .= "           when 13226276 then 'ADD' ";
    $sql .= "         end as grp ";
    $sql .= "  from field_data_field_sirius_trust_benefit tb ";
    $sql .= "  join node wb on wb.nid = tb.entity_id and wb.type = 'sirius_trust_worker_benefit' ";
    $sql .= "  join field_data_field_sirius_worker w on w.entity_type = 'node' and w.entity_id = wb.nid and w.deleted = 0 ";
    $sql .= "  left join field_data_field_sirius_trust_subscriber sub on sub.entity_type = 'node' and sub.entity_id = wb.nid and sub.deleted = 0 ";
    $sql .= "  join field_data_field_sirius_date_start ds on ds.entity_type = 'node' and ds.entity_id = wb.nid and ds.deleted = 0 ";
    $sql .= "  left join field_data_field_sirius_date_end de on de.entity_type = 'node' and de.entity_id = wb.nid and de.deleted = 0 ";
    $sql .= "  join mo on ds.field_sirius_date_start_value <= mo.ts ";
    $sql .= "         and (de.field_sirius_date_end_value is null or de.field_sirius_date_end_value >= mo.ts) ";
    $sql .= "  where tb.entity_type = 'node' and tb.bundle = 'sirius_trust_worker_benefit' and tb.deleted = 0 ";
    $sql .= "  and tb.field_sirius_trust_benefit_target_id in (2457510, 2457502, 8871542, 2457506, 2457519, 13226808, 2457515, 3113314, 13226275, 13226276) ";
    $sql .= "), ";

    // Coverage flags. own = the worker's own (subscriber) benefit; AD&D always counts as own.
    $sql .= "cov as ( ";
    $sql .= "  select worker_nid, ";
    $sql .= "         max(own and grp = 'HN') as hn, max(own and grp = 'KP') as kp, max(own and grp = 'MLK') as mlk, ";
    $sql .= "         max(own and grp = 'VSP') as vsp, ";
    $sql .= "         max(own and grp = 'DD') as dd, max(own and grp = 'LIB') as lib, max(own and grp = 'LADC') as ladc, ";
    $sql .= "         max(own and grp = 'ADD') as add_, ";
    $sql .= "         max((not own) and grp in ('HN','KP','MLK','DD','LIB','LADC')) as dep_cov ";
    $sql .= "  from ( ";
    $sql .= "    select worker_nid, grp, (grp = 'ADD' or coalesce(subscriber_nid, worker_nid) = worker_nid) as own ";
    $sql .= "    from active ";
    $sql .= "  ) a ";
    $sql .= "  group by worker_nid ";
    $sql .= "), ";

    // Tier lives: everyone covered under the subscriber, dependents included.
    $sql .= "tiers as ( ";
    $sql .= "  select subscriber_nid as worker_nid, ";
    $sql .= "         sum(grp = 'HN') as hn_l, sum(grp = 'KP') as kp_l, sum(grp = 'MLK') as mlk_l, sum(grp = 'VSP') as vsp_l ";
    $sql .= "  from active where subscriber_nid is not null group by subscriber_nid ";
    $sql .= "), ";

    $sql .= "base as ( ";
    $sql .= "  select p.employer_nid, p.worker_nid, ";
    $sql .= "         cast(p.employer_hours as double) as employer_hours, ";
    $sql .= "         cast(p.employer_hours_all as double) as employer_hours_all, ";
    foreach (array(1544, 1633, 1634, 1635, 1637, 1662, 1682, 1632, 1691, 1636, 1701) as $tid) {
      $sql .= "         cast(p.t$tid as double) as t$tid, ";
    }
    $sql .= "         cast(case when p.total_hours_basis > 0 then round(p.employer_hours_all / p.total_hours_basis, 2) else 0 end as double) as mult, ";
    $sql .= "         coalesce(c.hn,0) hn, coalesce(c.kp,0) kp, coalesce(c.mlk,0) mlk, coalesce(c.vsp,0) vsp, ";
    $sql .= "         coalesce(c.dd,0) dd, coalesce(c.lib,0) lib, coalesce(c.ladc,0) ladc, coalesce(c.add_,0) add_, ";
    $sql .= "         coalesce(c.dep_cov,0) dep_cov, ";
    $sql .= "         coalesce(t.hn_l,0) hn_l, coalesce(t.kp_l,0) kp_l, coalesce(t.mlk_l,0) mlk_l, coalesce(t.vsp_l,0) vsp_l ";
    $sql .= "  from pk p ";
    $sql .= "  left join cov c on c.worker_nid = p.worker_nid ";
    $sql .= "  left join tiers t on t.worker_nid = p.worker_nid ";
    $sql .= "), ";

    // NON ELIG uses all hours (v4.7 @non_elig_basis 'all'); COVERED = own medical or dental.
    $sql .= "flagged as ( ";
    $sql .= "  select b.*, ";
    $sql .= "         greatest(hn,kp,mlk) as medical, ";
    $sql .= "         greatest(dd,lib,ladc) as dental, ";
    $sql .= "         (employer_hours_all <> 0 and add_ = 0) as non_elig, ";
    $sql .= "         greatest(hn,kp,mlk,dd,lib,ladc) as is_covered ";
    $sql .= "  from base b ";
    $sql .= "), ";

    // One industry label per employer (the field is multi-valued).
    $sql .= "emp_ind as ( ";
    $sql .= "  select fi.entity_id as employer_nid, ";
    $sql .= "         case when count(distinct td.tid) > 1 then 'MULTIPLE' else max(td.name) end as industry ";
    $sql .= "  from field_data_field_sirius_industry fi ";
    $sql .= "  join taxonomy_term_data td on td.tid = fi.field_sirius_industry_tid ";
    $sql .= "  where fi.entity_type = 'node' and fi.bundle = 'grievance_shop' and fi.deleted = 0 ";
    $sql .= "  group by fi.entity_id ";
    $sql .= ") ";

    $sql .= "select ";
    if ($by_employer) {
      $sql .= "  emp.nid as employer_nid, ";
      $sql .= "  max(emp.title) as `Employer`, ";
      $sql .= "  max(eid.field_sirius_id_value) as `Employer ID`, ";
      $sql .= "  coalesce(max(ei.industry), 'NONE') as `Industry`, ";
    }
    else {
      $sql .= "  0 as employer_nid, ";
      $sql .= "  'ALL EMPLOYERS' as `Employer`, ";
      $sql .= "  null as `Employer ID`, ";
      $sql .= "  null as `Industry`, ";
    }
    $sql .= "  max(mo.report_ym) as `REPORT MONTH`, ";
    $sql .= "  max(mo.work_ym) as `WORK MONTH`, ";
    foreach (array('HN' => 'hn', 'KP' => 'kp', 'MLK' => 'mlk', 'VSP' => 'vsp') as $label => $c) {
      $sql .= "  round(sum(f.mult*f.$c),2) as `$label`, ";
      $sql .= "  round(sum(f.mult*(f.{$c}_l=1)),2) as `$label T1`, ";
      $sql .= "  round(sum(f.mult*(f.{$c}_l=2)),2) as `$label T2`, ";
      $sql .= "  round(sum(f.mult*(f.{$c}_l>2)),2) as `$label T3`, ";
    }
    $sql .= "  round(sum(f.mult*f.dd),2) as `DD`, ";
    $sql .= "  round(sum(f.mult*f.lib),2) as `UC-Liberty`, ";
    $sql .= "  round(sum(f.mult*f.ladc),2) as `LADC`, ";
    $sql .= "  round(sum(f.mult*(f.add_=1 and f.dental=0 and f.medical=0 and f.dep_cov=0)),2) as `NOT COVERED`, ";
    $sql .= "  round(sum(f.mult*(f.add_=1 and f.dental=0 and f.medical=0 and f.dep_cov=1)),2) as `REPORTED EMPLOYEE COVERED AS DEPENDENT`, ";
    $sql .= "  round(sum(f.employer_hours),2) as `HOURS`, ";
    $sql .= "  round(sum(f.mult*f.non_elig),2) as `NON ELIG`, ";
    $sql .= "  round(sum(case when f.non_elig=1 then f.employer_hours else 0 end),2) as `NON ELIG HRS`, ";
    $sql .= "  round(sum(case when f.non_elig=0 then f.employer_hours else 0 end),2) as `EL HRS`, ";
    $sql .= "  round(sum(f.mult*(f.add_=1 and f.dental=1 and f.medical=0)),2) as `DENTAL ONLY (NO MEDICAL)`, ";
    $sql .= "  round(sum(f.mult*f.medical),2) as `MEDICAL`, ";
    $sql .= "  round(sum(f.mult*f.dental),2) as `DENTAL`, ";
    $sql .= "  round(sum(f.mult*f.add_),2) as `AD&D`, ";
    $sql .= "  round(sum(f.mult*f.add_),2) as `ELIGIBLES`, ";
    $sql .= "  round(sum(f.mult*(f.add_=1 and f.employer_hours>0)),2) as `ELIGIBLES W/ PAID HRS`, ";
    $sql .= "  round(sum(case when f.non_elig=0 then f.employer_hours else 0 end) / nullif(sum(f.mult*(f.add_=1 and f.employer_hours>0)),0), 2) as `HRS PER ELIGIBLE`, ";
    $sql .= "  round(sum(f.mult*f.is_covered),2) as `COVERED`, ";
    $sql .= "  round(sum(f.mult*(f.is_covered=1 and f.employer_hours>0)),2) as `COVERED W/ PAID HRS`, ";
    $sql .= "  round(sum(case when f.is_covered=1 then f.employer_hours else 0 end) / nullif(sum(f.mult*(f.is_covered=1 and f.employer_hours>0)),0), 2) as `HRS PER COVERED`, ";
    $sql .= "  round(sum(f.mult*(f.employer_hours>0)),2) as `REPORTED EMPLOYEES`, ";
    $sql .= "  round(sum(f.employer_hours) / nullif(sum(f.mult*(f.employer_hours>0)),0), 2) as `HRS PER REPORTED EMPLOYEE`, ";
    $sql .= "  round(sum(f.employer_hours_all),2) as `HRS ALL TYPES`, ";
    $sql .= "  round(sum(f.employer_hours),2) as `HRS EMPLOYER-FUNDED (INCLUDED)`, ";
    $sql .= "  round(sum(f.employer_hours_all) - sum(f.employer_hours),2) as `HRS NON-EMPLOYER-FUNDED (EXCLUDED)`, ";
    $types = array(
      1544 => 'ACTIVE', 1633 => 'FMLA', 1634 => 'LOA', 1635 => 'MILITARY', 1637 => 'TERMINATED', 1662 => 'DECEASED',
      1682 => 'NO CHARGE', 1632 => 'DISABILITY', 1691 => 'INITIAL ELIG', 1636 => 'COBRA', 1701 => 'ECHP PURCHASED',
    );
    foreach ($types as $tid => $label) {
      $sql .= "  round(sum(f.t$tid),2) as `HRS $label`, ";
    }
    $sql .= "  round(sum(f.employer_hours_all - f.t1544 - f.t1633 - f.t1634 - f.t1635 - f.t1637 - f.t1662 ";
    $sql .= "            - f.t1682 - f.t1632 - f.t1691 - f.t1636 - f.t1701),2) as `HRS OTHER/UNTYPED`, ";
    $sql .= "  round(sum(f.mult*(f.is_covered=1 and f.employer_hours <= 0 and f.employer_hours_all > 0)),2) as `COVERED W/ ONLY EXCL HRS`, ";
    foreach ($types as $tid => $label) {
      $sql .= "  round(sum(f.mult*(f.is_covered=1 and f.t$tid>0)),2) as `COVERED W/ $label HRS`, ";
    }
    $sql .= "  count(distinct case when f.t1701 > 0 then f.worker_nid end) as `PEOPLE WHO BOUGHT HOURS`, ";
    $sql .= "  count(distinct case when f.t1701 > 0 and f.is_covered = 1 then f.worker_nid end) as `OF WHOM COVERED` ";
    $sql .= "from flagged f ";
    $sql .= "join mo ";
    $sql .= "join node emp on emp.nid = f.employer_nid and emp.title <> '' ";
    $sql .= "left join field_data_field_sirius_id eid on eid.entity_type = 'node' and eid.entity_id = emp.nid and eid.deleted = 0 ";
    $sql .= "left join emp_ind ei on ei.employer_nid = emp.nid ";
    $sql .= "where f.mult > 0 ";
    if ($by_employer) {
      $sql .= "group by emp.nid ";
      $sql .= "order by `Employer` ";
    }
    else {
      // One fund-wide row. With no group by, an empty month would still return
      // one row of nulls, so require at least one worker.
      $sql .= "having count(*) > 0 ";
    }

    return $sql;
  }
}
