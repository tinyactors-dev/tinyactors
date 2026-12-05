(: The design tokens (kit/design/tokens.xml), validated against their
   schema, as JSON for the build (kit/lib/kit.rb, Kit.tokens): every token
   with its theme, in order.

     sxml xquery --context-item=kit/design/tokens.xml --method=json kit/render/tokens.xq :)
import schema default element namespace "" at "../schema/tokens.xsd";

array {
  for $token in (validate strict { . })//token
  return map { 'name': string($token/@name), 'value': string($token/@value), 'theme': string($token/ancestor::theme/@name) }
}
