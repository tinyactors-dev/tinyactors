(: Whether a TypeScript declaration ($new) is a compatible extension of its
   earlier version ($old): the earlier one's syntax tree is the new one's
   with elements left out, each of them optional (a property or method
   signature marked `?`, an optional parameter). Anything else, such as a
   member or a union member removed, a type replaced or a parameter made
   required, is not. Prints `compatible` or `incompatible`.

   Two nodes match when they are the same kind, their own text (a `?`, an
   operator) is the same and, for a leaf, their text is; then the old
   node's child elements must match a subsequence of the new node's, in
   order, and every new child left over must be optional. Punctuation and
   keyword tokens are not compared, comments are left out. :)

declare namespace sxml = "urn:sxml";

declare variable $old external;
declare variable $new external;

declare function local:kids($node as element()) as element()* {
  $node/*[not(self::sxml:token or self::comment)]
};

declare function local:own-text($node as element()) as xs:string {
  string-join($node/text() ! normalize-space(.)[. ne ''], ' ')
};

declare function local:optional($node as element()) as xs:boolean {
  $node/self::optional_parameter
  or (($node/self::property_signature or $node/self::method_signature) and $node/text()[normalize-space(.) eq '?'])
};

declare function local:match($a as element(), $b as element()) as xs:boolean {
  node-name($a) eq node-name($b)
  and local:own-text($a) eq local:own-text($b)
  and (if (empty(local:kids($a)) and empty(local:kids($b)))
       then normalize-space(string($a)) eq normalize-space(string($b))
       else local:within(local:kids($a), local:kids($b)))
};

(: The old children, in order, within the new ones; the new ones skipped optional. :)
declare function local:within($old as element()*, $new as element()*) as xs:boolean {
  if (empty($old)) then every $extra in $new satisfies local:optional($extra)
  else if (empty($new)) then false()
  else if (local:match(head($old), head($new)) and local:within(tail($old), tail($new))) then true()
  else local:optional(head($new)) and local:within($old, tail($new))
};

let $a := tree-sitter:parse(string($old), 'typescript')/descendant-or-self::*[1]
let $b := tree-sitter:parse(string($new), 'typescript')/descendant-or-self::*[1]
return if (local:match($a, $b)) then 'compatible' else 'incompatible'
