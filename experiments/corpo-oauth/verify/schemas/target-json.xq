(: A target descriptor (verify/schemas/target.xsd) as JSON for verify/run.mjs. :)
declare namespace v="urn:corpo:verify";
let $t:=/v:target
return map{
 'name':string($t/@name),
 'description':string($t/v:description),
 'roles':array{$t/v:role/string()},
 'issuer':string($t/v:issuer),
 'resources':array{$t/v:resource/string()},
 'addresses':map:merge(for $a in $t/v:address return map{string($a/@purpose):string($a)}),
 'profile':string($t/v:profile),
 'features':array{$t/v:features/v:feature/@name/string()},
 'scopes':map:merge(for $s in $t/v:scope return map{string($s/@purpose):string($s)}),
 'accounts':array{for $a in $t/v:credentials/v:account return map{'login':string($a/@login),'password':string($a/@password)}},
 'clients':array{for $c in $t/v:credentials/v:client return map{'purpose':string($c/@purpose),'client_id':string($c/@id),'client_secret':string($c/@secret),'token_endpoint_auth_method':string($c/@auth-method),'redirect_uri':string($c/@redirect-uri)}},
 'trust':array{$t/v:trust/@ca-file/string()},
 'bindings':map:merge(for $b in $t/v:bindings/v:binding return map{string($b/@name):string($b/@module)}),
 'conduct':let $c:=$t/v:conduct return map{
   'kind':if($c) then string($c/@kind) else 'production',
   'ssrfProbes':if($c/@ssrf-probes) then xs:boolean($c/@ssrf-probes) else string($c/@kind)='test',
   'budget':if($c/@budget) then xs:integer($c/@budget) else 200,
   'intervalMs':if($c/@interval-ms) then xs:integer($c/@interval-ms) else 1000,
   'hosts':map:merge(for $h in $c/v:host return map{string($h/@name):if($h/@budget) then xs:integer($h/@budget) else 0})
 }
}
