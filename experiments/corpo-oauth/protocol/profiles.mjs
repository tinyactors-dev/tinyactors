// The compiled issuer profiles and compatibility profiles, free of Node: the
// server (through profile-config.mjs and compatibility-config.mjs, which check
// them against their XML) and the lab share them.
import{profiles}from'./profiles.generated.mjs';
import{profiles as compatibility}from'./compatibility.generated.mjs';
export function authorizationProfile(id){const profile=profiles.find(p=>p.id===id);if(!profile)throw Error('Unknown authorization profile '+id);if(typeof profile.oidc!=='boolean'||!Array.isArray(profile.scopes)||!profile.scopes.length||profile.oidc!==profile.scopes.includes('openid'))throw Error('Invalid compiled authorization profile; rebuild before starting');return profile}
export function compatibilityProfiles(){return structuredClone(compatibility)}
