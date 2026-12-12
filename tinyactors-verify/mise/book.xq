(: Resolve each local Markdown link beside the document that contains it. :)
let $paths := ('README.md', file:list('book', true(), '*.md') ! ('book/' || .))
let $docs := for $path in $paths
  let $doc := tree-sitter:parse(file:read-text($path), 'markdown')
  return map { 'path': $path, 'doc': $doc }
let $missing := for $item in $docs
  let $path := $item?path
  let $doc := $item?doc
  for $link in $doc//link_destination ! substring-before(string(.) || '#', '#')
  where $link ne '' and not(matches($link, '^[a-z]+:'))
    and not(file:exists(file:parent(file:resolve-path($path)) || '/' || $link))
  return $path || ' -> ' || $link
return if (exists($missing)) then error((), string-join($missing, '&#10;'))
  else array {
    for $item in $docs
    for $block in $item?doc//fenced_code_block[info_string/language = ('js', 'xml', 'sh', 'jsonl')]
    return map { 'path': $item?path, 'lang': string($block/info_string/language),
                 'source': string($block/code_fence_content) }
  }
