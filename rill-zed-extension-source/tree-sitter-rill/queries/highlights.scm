(comment) @comment
(string) @string
(escape_sequence) @constant.character.escape
(integer) @number
(boolean) @boolean
(type_name) @type
(signature (identifier) @function)
(clause (identifier) @function)
(binding (identifier) @variable)
(identifier) @variable
(keyword) @keyword
(operator) @operator
["(" ")" "[" "]" "{" "}"] @punctuation.bracket
["," ":" "::" "=>"] @punctuation.delimiter
