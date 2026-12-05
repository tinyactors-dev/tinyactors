// The ephemeral login plugin (slice 13 §3, decision "The app kit, point 2"): an IRC-like "pick a name and you're in".
// `POST /_chord/login` (public: `{ name }`) issues an ephemeral sign-in for `{ kind: "user", id: <fresh>, name }`
// (the app's principal type must allow it) and answers with its cookie. No account is stored. The sign-in ends with
// the browser (its cookie has no lifetime) or the server (ephemeral sign-ins are dropped whenever it starts); ending it
// with the client's last link waits for slice 11's clients (carry-over). An exported facet, as `defineUsers`.
import { defineFacet } from "../../host/index.js";
import { Http } from "../http/index.js";
import { newToken } from "./secrets.js";
import { SignIns } from "./sign-ins.js";
/** The longest name taken. */
const MAX_NAME = 40;
/** The ephemeral login plugin's server facet; a type error unless the app's principal type holds `EphemeralUser`. */
export function ephemeralLoginFacet(..._fits) {
    return defineFacet((_host, self) => self.contribute(Http, {
        routes: {
            "POST /_chord/login": {
                public: true,
                handler: async (request, ctx) => {
                    // A trust boundary: anyone may log in under a name.
                    const body = (await request.json(4096));
                    const name = typeof body?.name === "string" ? body.name.trim().slice(0, MAX_NAME) : "";
                    if (name === "")
                        return { kind: "error", status: 400 };
                    const principal = { kind: "user", id: newToken(12), name };
                    const signIns = await ctx.get(SignIns, {});
                    const secure = request.provenance.kind !== "local";
                    const issued = await signIns.issue({ principal, label: name, kind: "ephemeral", secure }, ctx);
                    return { kind: "json", value: principal, headers: { "Set-Cookie": issued.cookie } };
                },
            },
        },
    }));
}
//# sourceMappingURL=ephemeral.js.map