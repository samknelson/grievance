<?php

/**
 * OE Transition: Member Detail
 *
 * The member-level companion to "OE Transition: Summary". One row per
 * worker: the medical and dental plan they had elected on the last day of
 * one plan year (Dec 31), the plan they have elected on the first day of
 * the next (Jan 1), and a Category that describes both changes together
 * (for example "Same Med, New Dent" or "New Both").
 *
 * This is a separate report from the summary, not a view of it, because it
 * carries member names and so needs its own (admin) access, and because its
 * rows are per worker rather than one aggregate. It deliberately does NOT
 * extend the summary class: the batch runner loads only this file, so a
 * parent class in another file would not be defined. The election query
 * and the legacy test are therefore repeated here; keep them in step with
 * oe_transition.inc so the two reports reconcile.
 *
 * Rules (the same as the summary)
 *   - Source is the ELECTION (sirius_trust_worker_election), not WMB
 *     coverage: the question is what people elected at OE. An election is
 *     "on" a date when start <= date and (end is null or end >= date),
 *     compared on the date part only.
 *   - Two plans of one type on a date are shown as "Plan A + Plan B".
 *   - Legacy plans (title starting with one of $legacy_prefixes) are
 *     ignored when "Exclude legacy plans" is on.
 *   - Result per type: Same plan / Changed plan / New election (nothing
 *     before) / No election in Jan snapshot (nothing after). Blank when the
 *     worker has no election of that type on either date.
 *   - "New OE Election" is Y when the plan held on Jan 1 comes from an
 *     election whose type name contains "open" and that starts after
 *     Dec 31.
 *   - Category words: Same = same plan, New = changed plan, Added = new
 *     election, Dropped = no election in January.
 *
 * Row order: the framework reads rows back in row-key order (no ORDER BY in
 * the preview or the CSV download), so the row key is the sort: Category,
 * then last name, first name, worker NID.
 *
 * pks():   workers with any medical or dental election touching the two
 *          dates, chunked.
 * batch(): two grouped queries per chunk (elections, names); the
 *          snapshot, results and category are worked out in PHP.
 */

class Sirius_Smf_Report_Oe_Transition_Detail extends Report_Cache_Report_Generator {
  public $type = 'sirius-smf-oe-transition-detail';

  // Benefit type IDs (field_sirius_id). The columns are fixed to these two.
  public $types = array('MEDICAL', 'DENTAL');

  // Legacy plans, matched case-insensitively on the start of the plan title.
  // Keep in step with oe_transition.inc.
  public $legacy_prefixes = array('Placeholder Historical', 'United Concordia', 'EHS');

  public function info($result = array()) {
    $result = array(
      'name' => t('OE Transition: Member Detail'),
      'description' => t('One row per worker: medical and dental plan before and after open enrollment (Dec 31 vs Jan 1), with a category for the combined change.'),
      'access' => 'sirius trust admin',
      'preview' => array(
        'default_display_fields' => array(
          'worker_nid',
          'first_name',
          'last_name',
          'med_before',
          'med_after',
          'den_before',
          'den_after',
          'category',
        ),
        'preview_links' => TRUE,
      ),
      'dashboard' => TRUE,
      'module' => 'sirius_smf',
      'file' => 'reports/oe_transition_detail.inc',
      'row_encoding' => 'json',
    );

    return parent::info($result);
  }

  public function fields() {
    $fields = array();
    $fields['worker_nid'] = 'NID';
    $fields['first_name'] = 'First Name';
    $fields['last_name']  = 'Last Name';
    $fields['med_before'] = 'Medical Before';
    $fields['med_after']  = 'Medical After';
    $fields['med_result'] = 'Medical Result';
    $fields['med_oe']     = 'Medical New OE Election';
    $fields['den_before'] = 'Dental Before';
    $fields['den_after']  = 'Dental After';
    $fields['den_result'] = 'Dental Result';
    $fields['den_oe']     = 'Dental New OE Election';
    $fields['category']   = 'Category';
    return $fields;
  }

  public function preview_links($row) {
    $links = array();
    if ($row['worker_nid']) { $links['node/' . $row['worker_nid']] = 'Worker'; }
    return $links;
  }

  public function form() {
    $form['plan_year'] = array(
      '#type' => 'select',
      '#title' => t('New Plan Year'),
      '#description' => t('Compares elections on December 31 of the prior year with elections on January 1 of this year.'),
      '#options' => $this->plan_year_options(),
      '#default_value' => date('Y') + 1,
      '#required' => TRUE,
    );

    $form['changes_only'] = array(
      '#type' => 'checkbox',
      '#title' => t('Only workers with a change'),
      '#description' => t('Hides workers whose medical and dental plans are both unchanged. Turn off to list everyone.'),
      '#default_value' => 1,
    );

    $form['exclude_legacy'] = array(
      '#type' => 'checkbox',
      '#title' => t('Exclude legacy plans'),
      '#description' => t('Ignores plans whose name starts with: @list.', array('@list' => implode(', ', $this->legacy_prefixes))),
      '#default_value' => 1,
    );

    return $form;
  }

  /** Three plan years back through next year. */
  public function plan_year_options() {
    $options = array();
    for ($y = date('Y') + 1; $y >= date('Y') - 3; --$y) {
      $options[$y] = $y . ' (Dec 31, ' . ($y - 1) . ' to Jan 1, ' . $y . ')';
    }
    return $options;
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

  /** array($before_dt, $after_dt) as 'YYYY-MM-DD', or NULL for a bad year. */
  public function dates($parameters) {
    $year = intval($parameters['plan_year']);
    if ($year < 2000) { return NULL; }
    return array(($year - 1) . '-12-31', $year . '-01-01');
  }

  /**
   * Workers holding any medical or dental election whose window touches the
   * two dates. Legacy plans are not filtered here; batch() drops a worker
   * who is left with nothing once they are removed.
   */
  public function pks(&$form_state) {
    $parameters = $form_state['values']['parameters'];
    $dates = $this->dates($parameters);
    if (!$dates) { return array(); }
    list ($before_dt, $after_dt) = $dates;

    $sql = "select distinct ew.field_sirius_worker_target_id as worker_nid ";
    $sql .= $this->election_from_sql();
    $sql .= "and eds.field_sirius_date_start_value < :after_next ";
    $sql .= "and (ede.field_sirius_date_end_value is null or ede.field_sirius_date_end_value >= :before_start) ";
    $sql .= "order by ew.field_sirius_worker_target_id ";

    $stmt = sirius_sql_query($sql, $this->date_args($before_dt, $after_dt));

    $pks = array();
    while ($hr = $stmt->fetchAssoc()) {
      $pks[] = $hr['worker_nid'] + 0;
    }

    return array_chunk($pks, 100);
  }

  public function batch($worker_nids, $values, &$context) {
    $parameters = $values['parameters'];
    $dates = $this->dates($parameters);
    if (!$dates || !$worker_nids) { return NULL; }
    list ($before_dt, $after_dt) = $dates;

    $changes_only = $parameters['changes_only'] ? TRUE : FALSE;
    $exclude_legacy = $parameters['exclude_legacy'] ? TRUE : FALSE;

    // ------------------------------------------------------------------
    // Snapshot: worker => type => plans held on each date.
    // ------------------------------------------------------------------
    $snap = array();
    foreach ($this->election_rows($worker_nids, $before_dt, $after_dt) as $hr) {
      if ($exclude_legacy && $this->is_legacy($hr['plan'])) { continue; }

      // The SQL type match is case-insensitive; the PHP keys are not.
      $btype = strtoupper($hr['btype']);
      if (!in_array($btype, $this->types)) { continue; }

      $start = substr($hr['d_start'], 0, 10);
      $end = $hr['d_end'] ? substr($hr['d_end'], 0, 10) : NULL;
      $on_before = ($start <= $before_dt) && ($end === NULL || $end >= $before_dt);
      $on_after  = ($start <= $after_dt)  && ($end === NULL || $end >= $after_dt);
      if (!$on_before && !$on_after) { continue; }

      $nid = $hr['worker_nid'] + 0;
      if (!isset($snap[$nid][$btype])) {
        $snap[$nid][$btype] = array('before' => array(), 'after' => array(), 'oe_new' => FALSE);
      }
      if ($on_before) { $snap[$nid][$btype]['before'][$hr['plan']] = TRUE; }
      if ($on_after)  { $snap[$nid][$btype]['after'][$hr['plan']] = TRUE; }

      // A new open-enrollment election in force on the after-date.
      if ($on_after && $start > $before_dt && stripos((string) $hr['etype'], 'open') !== FALSE) {
        $snap[$nid][$btype]['oe_new'] = TRUE;
      }
    }

    if (!$snap) { return NULL; }
    $names = $this->names(array_keys($snap));

    // ------------------------------------------------------------------
    // Rows.
    // ------------------------------------------------------------------
    $rows = array();
    foreach ($snap as $nid => $by_type) {
      $med = $this->transition(isset($by_type['MEDICAL']) ? $by_type['MEDICAL'] : NULL);
      $den = $this->transition(isset($by_type['DENTAL']) ? $by_type['DENTAL'] : NULL);

      if ($changes_only) {
        $med_changed = $med && $med['word'] != 'Same';
        $den_changed = $den && $den['word'] != 'Same';
        if (!$med_changed && !$den_changed) { continue; }
      }

      $first = isset($names[$nid]) ? $names[$nid]['first'] : '';
      $last  = isset($names[$nid]) ? $names[$nid]['last'] : '';
      $category = $this->category($med, $den);

      $row = array();
      $row['worker_nid'] = $nid;
      $row['first_name'] = $first;
      $row['last_name']  = $last;
      $row['med_before'] = $med ? $med['before'] : '';
      $row['med_after']  = $med ? $med['after'] : '';
      $row['med_result'] = $med ? $med['result'] : '';
      $row['med_oe']     = $med ? $med['oe'] : '';
      $row['den_before'] = $den ? $den['before'] : '';
      $row['den_after']  = $den ? $den['after'] : '';
      $row['den_result'] = $den ? $den['result'] : '';
      $row['den_oe']     = $den ? $den['oe'] : '';
      $row['category']   = $category;

      $rows[$this->row_key($category, $last, $first, $nid)] = $row;
    }

    return array('is_multiple' => TRUE, 'rows' => $rows);
  }

  /**
   * One type's snapshot => before / after / result / word / oe, or NULL
   * when the worker has no election of that type on either date.
   */
  public function transition($s) {
    if (!$s) { return NULL; }

    $before = array_keys($s['before']);
    $after = array_keys($s['after']);
    if (!$before && !$after) { return NULL; }
    usort($before, 'strcasecmp');
    usort($after, 'strcasecmp');
    $plan_before = $before ? implode(' + ', $before) : '(none)';
    $plan_after  = $after ? implode(' + ', $after) : '(none)';

    if (!$before) {
      $result = 'New election';
      $word = 'Added';
    } else if (!$after) {
      $result = 'No election in Jan snapshot';
      $word = 'Dropped';
    } else if ($plan_before === $plan_after) {
      $result = 'Same plan';
      $word = 'Same';
    } else {
      $result = 'Changed plan';
      $word = 'New';
    }

    return array(
      'before' => $plan_before,
      'after' => $plan_after,
      'result' => $result,
      'word' => $word,
      'oe' => $s['oe_new'] ? 'Y' : 'N',
    );
  }

  /**
   * Both changes in one label. When exactly one side is unchanged it is
   * named first ("Same Med, New Dent" / "Same Dent, New Med").
   */
  public function category($med, $den) {
    $mt = $med ? $med['word'] : NULL;
    $dt = $den ? $den['word'] : NULL;

    if ($mt === NULL && $dt === NULL) { return ''; }
    if ($dt === NULL) { return $mt . ' Med, No Dental'; }
    if ($mt === NULL) { return $dt . ' Dent, No Medical'; }
    if ($mt == $dt) { return $mt . ' Both'; }
    if ($mt == 'Same') { return 'Same Med, ' . $dt . ' Dent'; }
    if ($dt == 'Same') { return 'Same Dent, ' . $mt . ' Med'; }
    return $mt . ' Med, ' . $dt . ' Dent';
  }

  /**
   * Sortable row key: Category, last name, first name, NID. Names are
   * trimmed so the key stays inside the 255-character report_row_pk
   * column; the NID keeps it unique.
   */
  public function row_key($category, $last, $first, $nid) {
    return implode('|', array(
      $category,
      // drupal_* are multibyte-safe; plain substr could cut an accented
      // character in half and make the key invalid UTF-8.
      drupal_substr(drupal_strtoupper(trim($last)), 0, 40),
      drupal_substr(drupal_strtoupper(trim($first)), 0, 40),
      sprintf('%010d', $nid),
    ));
  }

  /**
   * Shared FROM / WHERE for the election queries: every election + benefit
   * of a medical or dental type. Ends inside the WHERE so callers append
   * "and ..." clauses.
   */
  public function election_from_sql() {
    $type_list = array();
    foreach ($this->types as $t) { $type_list[] = "'" . db_escape_table($t) . "'"; }
    $type_list = implode(',', $type_list);

    $sql = "from field_data_field_sirius_worker ew ";
    $sql .= "join node e on e.nid = ew.entity_id and e.type = 'sirius_trust_worker_election' ";
    $sql .= "join node wk on wk.nid = ew.field_sirius_worker_target_id and wk.type = 'sirius_worker' ";
    $sql .= "join field_data_field_sirius_trust_benefits eb ";
    $sql .= "  on eb.entity_type = 'node' and eb.entity_id = e.nid and eb.deleted = 0 ";
    $sql .= "join node bn on bn.nid = eb.field_sirius_trust_benefits_target_id ";
    $sql .= "join field_data_field_sirius_trust_benefit_type bty ";
    $sql .= "  on bty.entity_type = 'node' and bty.entity_id = bn.nid and bty.deleted = 0 ";
    $sql .= "join field_data_field_sirius_id bt ";
    $sql .= "  on bt.entity_type = 'taxonomy_term' and bt.deleted = 0 ";
    $sql .= "  and bt.entity_id = bty.field_sirius_trust_benefit_type_tid ";
    $sql .= "  and bt.field_sirius_id_value in ($type_list) ";
    $sql .= "join field_data_field_sirius_date_start eds ";
    $sql .= "  on eds.entity_type = 'node' and eds.entity_id = e.nid and eds.deleted = 0 ";
    $sql .= "left join field_data_field_sirius_date_end ede ";
    $sql .= "  on ede.entity_type = 'node' and ede.entity_id = e.nid and ede.deleted = 0 ";
    $sql .= "left join field_data_field_sirius_trust_election_type et ";
    $sql .= "  on et.entity_type = 'node' and et.entity_id = e.nid and et.deleted = 0 ";
    $sql .= "left join taxonomy_term_data tt on tt.tid = et.field_sirius_trust_election_type_tid ";
    $sql .= "where ew.entity_type = 'node' ";
    $sql .= "and ew.bundle = 'sirius_trust_worker_election' ";
    $sql .= "and ew.deleted = 0 ";
    return $sql;
  }

  /**
   * Starts on or before the after-date (any time that day), and has not
   * ended before the before-date.
   */
  public function date_args($before_dt, $after_dt) {
    return array(
      ':after_next' => date('Y-m-d', strtotime($after_dt . ' +1 day')) . ' 00:00:00',
      ':before_start' => $before_dt . ' 00:00:00',
    );
  }

  /** One row per election + benefit for this chunk's workers. */
  public function election_rows($worker_nids, $before_dt, $after_dt) {
    $list = $this->int_list($worker_nids);
    if (!$list) { return array(); }

    $sql = "select ew.field_sirius_worker_target_id as worker_nid, ";
    $sql .= "bt.field_sirius_id_value as btype, ";
    $sql .= "bn.title as plan, ";
    $sql .= "eds.field_sirius_date_start_value as d_start, ";
    $sql .= "ede.field_sirius_date_end_value as d_end, ";
    $sql .= "tt.name as etype ";
    $sql .= $this->election_from_sql();
    $sql .= "and ew.field_sirius_worker_target_id in ($list) ";
    $sql .= "and eds.field_sirius_date_start_value < :after_next ";
    $sql .= "and (ede.field_sirius_date_end_value is null or ede.field_sirius_date_end_value >= :before_start) ";

    $stmt = sirius_sql_query($sql, $this->date_args($before_dt, $after_dt));

    $out = array();
    while ($hr = $stmt->fetchAssoc()) { $out[] = $hr; }
    return $out;
  }

  /** worker_nid => array('first' => ..., 'last' => ...). One query per chunk. */
  public function names($worker_nids) {
    $out = array();
    $list = $this->int_list($worker_nids);
    if (!$list) { return $out; }

    $sql = "select nm.entity_id as worker_nid, ";
    $sql .= "nm.field_sirius_name_given as first_name, ";
    $sql .= "nm.field_sirius_name_family as last_name ";
    $sql .= "from field_data_field_sirius_name nm ";
    $sql .= "where nm.entity_type = 'node' ";
    $sql .= "and nm.bundle = 'sirius_worker' ";
    $sql .= "and nm.deleted = 0 ";
    $sql .= "and nm.delta = 0 ";
    $sql .= "and nm.entity_id in ($list) ";

    $stmt = sirius_sql_query($sql, array());
    while ($hr = $stmt->fetchAssoc()) {
      $out[$hr['worker_nid'] + 0] = array(
        'first' => (string) $hr['first_name'],
        'last' => (string) $hr['last_name'],
      );
    }
    return $out;
  }

  public function is_legacy($title) {
    foreach ($this->legacy_prefixes as $prefix) {
      if (stripos($title, $prefix) === 0) { return TRUE; }
    }
    return FALSE;
  }

  public function int_list($nids) {
    $list = array();
    foreach ($nids as $nid) { $list[] = intval($nid); }
    return implode(',', $list);
  }
}
