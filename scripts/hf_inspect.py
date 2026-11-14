#!/usr/bin/env python3
import json
import os
import sys
from pathlib import Path
from huggingface_hub import HfApi, hf_hub_download

token = os.environ.get("HF_TOKEN")
if not token:
    raise SystemExit("HF_TOKEN missing")

target_name = os.environ.get("HF_TARGET", "sla1")
api = HfApi(token=token)

me = api.whoami()
username = me.get("name")
orgs = [o.get("name") for o in me.get("orgs", []) if o.get("name")]

report = {
    "user": username,
    "account_type": me.get("type"),
    "token_role": me.get("auth", {}).get("accessToken", {}).get("role"),
    "orgs": orgs,
    "target": target_name,
    "found": [],
    "all_user_repos": {},
}

candidates = [f"{ns}/{target_name}" for ns in [username, *orgs] if ns]
if "/" in target_name:
    candidates.insert(0, target_name)

# Also list user's repos across types so we don't miss case differences or org repos
for rtype in ("model", "dataset", "space"):
    try:
        if rtype == "model":
            items = list(api.list_models(author=username))
        elif rtype == "dataset":
            items = list(api.list_datasets(author=username))
        else:
            items = list(api.list_spaces(author=username))
        report["all_user_repos"][rtype] = [
            {"id": it.id, "private": getattr(it, "private", None)}
            for it in items
        ]
        for it in items:
            short = it.id.split("/", 1)[-1]
            if short.lower() == target_name.lower() and it.id not in candidates:
                candidates.append(it.id)
    except Exception as exc:
        report["all_user_repos"][rtype] = f"error: {type(exc).__name__}: {exc}"

seen = set()
out_dir = Path("ci-results/hf-sla1")
out_dir.mkdir(parents=True, exist_ok=True)
previews_dir = out_dir / "previews"
previews_dir.mkdir(parents=True, exist_ok=True)

TEXT_EXTS = {
    ".md", ".txt", ".json", ".yaml", ".yml", ".py", ".sh",
    ".toml", ".cfg", ".ini", ".csv", ".tsv", ".js", ".ts",
    ".html", ".css", ".dockerfile", ".gitignore", ".gitattributes",
}

for repo_id in candidates:
    for rtype in ("model", "dataset", "space"):
        key = (rtype, repo_id)
        if key in seen:
            continue
        seen.add(key)
        try:
            info = api.repo_info(repo_id=repo_id, repo_type=rtype, files_metadata=True)
        except Exception:
            continue

        entry = {
            "repo_id": info.id,
            "repo_type": rtype,
            "private": getattr(info, "private", None),
            "sha": getattr(info, "sha", None),
            "last_modified": str(getattr(info, "last_modified", "")),
            "card_data": getattr(info, "card_data", None).to_dict() if getattr(info, "card_data", None) else None,
            "tags": getattr(info, "tags", None),
            "sdk": getattr(info, "sdk", None),
            "runtime": None,
            "files": [],
        }

        if rtype == "space":
            try:
                rt = api.get_space_runtime(repo_id=info.id)
                entry["runtime"] = {
                    "stage": getattr(rt, "stage", None),
                    "hardware": getattr(rt, "hardware", None),
                    "requested_hardware": getattr(rt, "requested_hardware", None),
                }
            except Exception as exc:
                entry["runtime"] = {"error": f"{type(exc).__name__}: {exc}"}

        siblings = getattr(info, "siblings", []) or []
        for s in siblings:
            fname = s.rfilename
            size = getattr(s, "size", None)
            lfs = getattr(s, "lfs", None)
            fmeta = {
                "path": fname,
                "size": size,
                "is_lfs": bool(lfs),
            }
            entry["files"].append(fmeta)

            # Download small text files (<= 64 KB) for immediate inspection, scrubbing anything token-like
            ext = Path(fname).suffix.lower()
            base = Path(fname).name.lower()
            is_text_candidate = (
                ext in TEXT_EXTS
                or base in {"dockerfile", "makefile", "requirements.txt", "readme", "license", "procfile"}
            )
            if is_text_candidate and (size is None or size <= 65536) and not lfs:
                try:
                    local_path = hf_hub_download(
                        repo_id=info.id,
                        filename=fname,
                        repo_type=rtype,
                        token=token,
                    )
                    raw = Path(local_path).read_bytes()
                    text = raw.decode("utf-8", errors="replace")
                    if token in text:
                        text = text.replace(token, "[REDACTED_HF_TOKEN]")
                    safe_rel = Path(f"{rtype}__{info.id.replace('/', '__')}") / fname
                    dest_path = previews_dir / safe_rel
                    dest_path.parent.mkdir(parents=True, exist_ok=True)
                    dest_path.write_text(text[:65536], encoding="utf-8")
                    fmeta["preview_saved"] = str(dest_path.relative_to(out_dir))
                except Exception as exc:
                    fmeta["preview_error"] = f"{type(exc).__name__}: {exc}"

        report["found"].append(entry)

report_path = out_dir / "report.json"
txt = json.dumps(report, indent=2, ensure_ascii=False, default=str)
if token in txt:
    txt = txt.replace(token, "[REDACTED_HF_TOKEN]")
report_path.write_text(txt + "\n", encoding="utf-8")
print(f"Saved report to {report_path}. Matched {len(report['found'])} repo(s).")
