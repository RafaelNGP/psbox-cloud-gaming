const feedback = document.querySelector("#shop-feedback");
let saving = false;

document.querySelector(".shop-columns").addEventListener("submit", async (event) => {
    const form = event.target;
    const card = form.closest(".shop-card");
    if (!card) return;
    event.preventDefault();
    if (saving) return;
    saving = true;
    const data = new URLSearchParams(new FormData(form, event.submitter));
    const buttons = [...card.querySelectorAll("button")];
    buttons.forEach(button => { button.disabled = true; });

    try {
        const response = await fetch(form.getAttribute("action"), {method: "POST", body: data});
        if (!response.ok) {
            feedback.textContent = response.status === 409
                ? feedback.dataset.conflict
                : feedback.dataset.failed;
            return;
        }
        const page = new DOMParser().parseFromString(await response.text(), "text/html");
        const updated = page.getElementById(card.id);
        if (!updated) throw new Error("Item ausente na resposta");

        if (updated.parentElement.id === card.parentElement.id) {
            card.replaceWith(updated);
        } else {
            // Move the existing card to preserve any unsaved price edits.
            card.querySelector('form[action="/loja/visibilidade"]').replaceWith(
                updated.querySelector('form[action="/loja/visibilidade"]')
            );
            const column = document.getElementById(updated.parentElement.id);
            const next = [...column.children].find(child => child.id > card.id);
            column.insertBefore(card, next || null);
        }
        document.querySelector("#shop-history").replaceWith(page.querySelector("#shop-history"));
        feedback.textContent = page.querySelector(".notice")?.textContent || feedback.dataset.updated;
    } catch {
        feedback.textContent = feedback.dataset.refreshFailed;
    } finally {
        buttons.forEach(button => { button.disabled = false; });
        saving = false;
    }
});
