(: The corpus's pinned projects, one a line: id, repository URL and commit,
   separated by tabs, read from the specification's <corpus> element.
   Run with sxml xquery --context-item=spec/tinyscript.xml census/projects.xq. :)
declare option Q{http://www.w3.org/2010/xslt-xquery-serialization}method "text";
string-join(
  for $project in //corpus/project
  order by string($project/@id)
  return string-join(($project/@id, $project/@href, $project/@commit), '&#9;') || '&#10;')
