(function ($) {
  // Clicking a month in "Outstanding Statement Charges" fills in the picker for that payment.
  // It does not save; staff still click "Save".
  Drupal.behaviors.siriusLedgerStatementMonthBackfill = {
    attach: function (context, settings) {
      $('a.sirius_ledger_smb_pick', context).once('sirius-ledger-smb').click(function (e) {
        e.preventDefault();
        var parts = String($(this).attr('data-ym')).split('-');
        var $action = $('#sirius_ledger_smb_action_' + $(this).attr('data-nid'));
        var $month = $action.find('select[name$="[month]"]');
        var $year = $action.find('select[name$="[year]"]');
        if (!$month.length || !$year.length) { return; }
        // Only years that the picker offers can be saved.
        if (!$year.find('option[value="' + parts[0] + '"]').length) { return; }
        $year.val(parts[0]);
        $month.val(parts[1]);
      });

      // Same idea on the category list: clicking a category fills in the dropdown. It does not save.
      $('a.sirius_ledger_smb_pick_category', context).once('sirius-ledger-smb').click(function (e) {
        e.preventDefault();
        var $action = $('#sirius_ledger_smb_action_' + $(this).attr('data-nid'));
        var $category = $action.find('select[name$="[category]"]');
        var value = String($(this).attr('data-category'));
        if (!$category.length || !$category.find('option[value="' + value + '"]').length) { return; }
        $category.val(value);
      });
    }
  };
})(jQuery);
