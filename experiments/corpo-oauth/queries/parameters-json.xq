declare namespace p="urn:corpo:parameters";
map:merge(for $endpoint in /p:parameters/p:endpoint return map:entry(string($endpoint/@path),map:merge(for $param in $endpoint/p:parameter return map:entry(string($param/@name),map{'repeat':$param/@repeat='true'}))))
