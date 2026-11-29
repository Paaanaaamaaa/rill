module.exports = grammar({
  name: 'rill',
  extras: $ => [/[ \t\r\n]+/, $.comment],
  word: $ => $.identifier,
  rules: {
    source_file: $ => repeat($._statement),
    _statement: $ => choice($.signature, $.clause, $.binding, $.expression),
    signature: $ => seq($.identifier, ':', $.type, optional(seq('=>', $.type))),
    clause: $ => seq($.identifier, '::', optional($.pattern), '=>', $.expression),
    binding: $ => seq($.identifier, optional(seq(':', $.type)), choice('<~', '<~!'), $.expression),
    pattern: $ => choice($.identifier, $.integer, $.boolean, $.string, seq('(', $.pattern, ')'), seq('[', optional(commaSep1($.pattern)), ']')),
    type: $ => choice($.type_name, seq('[', $.type, optional('..'), ']')),
    type_name: $ => /(?:bool|str|[iu][0-9]{1,3})/,
    expression: $ => choice(seq($.operator, $.expression), seq($.atom, repeat(choice(seq($.operator, $.atom), $.atom)))),
    atom: $ => choice($.keyword, $.identifier, $.integer, $.boolean, $.string, seq('(', $.expression, ')'), seq('[', optional(commaSep1($.expression)), ']')),
    operator: $ => choice('<~!', '>>!', '<~', '~!', '::', '=>', '?|', '..', '**', '<<', '>>', '<?', '@?', '!?', '+', '-', '*', '/', '%', '#', '~', '^', '!', '<', '>', '=', '&', '|', ',', ':', '@', '(', ')', '[', ']', '{', '}'),
    keyword: $ => choice('orbit', 'fixpoint', 'quiesce'),
    identifier: $ => /[A-Za-z_][A-Za-z0-9_]*/,
    integer: $ => /[0-9]+/,
    boolean: $ => choice('#t', '#f'),
    string: $ => seq('"', repeat(choice($.escape_sequence, /[^"\\\n]+/)), '"'),
    escape_sequence: $ => token(seq('\\', /[nt"\\0]/)),
    comment: $ => token(seq('%%', /.*/)),
  }
});
function commaSep1(rule) { return seq(rule, repeat(seq(',', rule))); }
