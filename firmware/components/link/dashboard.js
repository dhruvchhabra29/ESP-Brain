"use strict";
const byId = id => document.getElementById(id);
const value = id => byId(id).value.trim();
byId("run").addEventListener("click", async () => {
    const button = byId("run");
    const status = byId("status");
    const output = byId("output");
    const action = value("action");
    const selected = value("selector");
    const body = {project: value("project"), kind: value("kind")};
    if (value("topic")) body.topic = value("topic");
    if (selected) body[["context", "search"].includes(action) ? "keyword" : "id"] = selected;
    if (!value("client") || !value("token") || !body.project) {
        status.textContent = "Enter your client ID, token and project.";
        return;
    }
    button.disabled = true;
    status.textContent = "Requesting…";
    output.textContent = "";
    try {
        const result = await fetch("/v1/" + action, {
            method: "POST", cache: "no-store", credentials: "omit",
            headers: {
                "Authorization": "Bearer " + value("token"),
                "X-Brain-Client": value("client"), "Content-Type": "application/json"
            },
            body: JSON.stringify(body), signal: AbortSignal.timeout(15000)
        });
        status.textContent = result.ok ? "Complete" : "Request failed (" + result.status + ")";
        output.textContent = await result.text();
    } catch {
        status.textContent = "Connection unavailable.";
    } finally {
        button.disabled = false;
    }
});
