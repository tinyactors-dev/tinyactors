xquery version "4.0";

(:~ "yes" when the file has an element with the id $id, else "no". :)
declare option output:method "text";
declare variable $id external;

if (exists(//*[@id = $id])) then 'yes' else 'no'
