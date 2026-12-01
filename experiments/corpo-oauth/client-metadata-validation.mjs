// The HTTP processor's cache admission for client ID metadata documents. It
// admits a JSON object that names the requested client; whether the metadata
// is acceptable is the client-metadata chart's decision, and a document that
// chart refuses is forgotten (http.document.forget) so it is fetched again.
import {forgetDocument} from './document-fetch.mjs';
export function validClientMetadata(body,identifier){
  return !!body && typeof body==='object' && !Array.isArray(body) && body.client_id===identifier && typeof body.client_name==='string';
}
export function clientMetadataFetchOptions(identifier,policy){
  return {maxBytes:5120,validationKey:'client-metadata:'+identifier+':'+JSON.stringify(policy),validate:body=>validClientMetadata(body,identifier)};
}
export function forgetClientMetadata(identifier,policy){
  const {validationKey}=clientMetadataFetchOptions(identifier,policy);
  forgetDocument(identifier,{validationKey});
}
