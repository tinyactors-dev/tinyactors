// A test browser follows only the same-origin credential-cleanup redirect.
// OAuth redirects to application destinations remain visible to each test.
export async function browserFetch(input,options={}){
 const response=await globalThis.fetch(input,options);
 const url=new URL(typeof input==='string'||input instanceof URL?input:input.url);
 const location=response.headers.get('location');
 if(response.status!==303||!['/login/google/callback','/login/authentication/callback'].includes(url.pathname)||!location)return response;
 const destination=new URL(location,url);if(destination.origin!==url.origin||destination.pathname!=='/continue')return response;
 const headers=new Headers(options.headers);const cookies=response.headers.getSetCookie?.()||[];
 if(cookies.length)headers.set('Cookie',cookies.map(c=>c.split(';')[0]).join('; '));
 await response.body?.cancel();return globalThis.fetch(destination,{method:'GET',redirect:'manual',headers,signal:options.signal});
}
