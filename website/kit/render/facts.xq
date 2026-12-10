(: Fact reference check, run by Kit::Site#validate! on content/site.xml:
   verifies every <fact ref="..."/> across site.xml, pages, and posts
   resolves to a <fact id="..."> in <facts src="..."/>. :)
declare namespace s = "https://www.tinyactors.dev/ns/site";
declare namespace fa = "https://www.tinyactors.dev/ns/facts";

let $site := /s:site
let $pages := (
  $site/s:pages/s:page ! doc(resolve-uri(@src, base-uri($site)))/s:page,
  ($site/s:pages/s:posts ! resolve-uri(@src, base-uri($site)))
    ! sort(uri-collection(. || '?select=*.xml')) ! doc(.)/s:page
)
let $facts-doc := if ($site/s:facts/@src) then doc(resolve-uri($site/s:facts/@src, base-uri($site)))/fa:facts else ()
let $ids := $facts-doc/fa:fact/@id ! string(.)
let $uses := ($site, $pages)//s:fact
let $unresolved := array {
  for $use in $uses
  let $ref := string($use/@ref)
  where empty($facts-doc) or not($ref = $ids)
  return map {
    'file': replace(string(base-uri($use)), '^.*/content/', 'content/'),
    'ref': $ref,
    'reason': if (empty($facts-doc)) then 'site.xml declares no <facts src="..."/>' else 'unresolved fact ref'
  }
}
return map {
  'facts': count($ids),
  'refs': count($uses),
  'unresolved': $unresolved
}
