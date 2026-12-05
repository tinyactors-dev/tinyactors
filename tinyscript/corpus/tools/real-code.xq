(: The plan of mise run real-code, as tab-separated lines for its Ruby (packet p0-corpus-real):
 :   library NAME
 :   entry   LIBRARY SPECIFIER FILE     (FILE relative to corpus/)
 :   files   LIBRARY DIRECTORY          (a vendored package's directory, relative to corpus/)
 :   test    LIBRARY PROGRAM            (a corpus program of kind test, with a transcript)
 : from corpus/real-code.xml and corpus/selection.xml. Run with the context item corpus/real-code.xml. :)
declare default element namespace "urn:tinyscript:corpus";
declare variable $selection := doc(resolve-uri('selection.xml', base-uri(/)))/selection;

string-join(
  for $library in /real-code/library
  let $name := string($library/@name)
  return (
    'library&#9;' || $name,
    for $vendor in $library/vendor
    let $record := $selection/vendor[@name = $vendor/@name]
    return (
      'files&#9;' || $name || '&#9;vendor/' || $record/@name || '@' || $record/@version,
      $record/package[not(starts-with(@specifier, '.'))][empty($vendor/@except) or not(matches(@specifier, $vendor/@except))] ! string-join(('entry', $name, @specifier, @to), '&#9;')),
    for $tests in $library/tests
    for $program in $selection/project[@id = $tests/@project]/program[@kind = 'test']
    where (empty($tests/@prefix) or starts-with($program/@name, $tests/@prefix)) and
          (empty($tests/@except) or not(starts-with($program/@name, $tests/@except)))
    return 'test&#9;' || $name || '&#9;' || $program/@name),
  '&#10;')
