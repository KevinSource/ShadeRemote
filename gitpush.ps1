# gitpush.ps1 - stage all changes, commit with a message, push the branch and all tags
#                If there is nothing to commit, it still pushes any unpushed commits and new tags.
# Usage:  .\gitpush.ps1                 (prompts for message)
#         .\gitpush.ps1 "Fix PWM timing" (message on the command line)

param([string]$Message)

# Work in the folder this script lives in
Set-Location -LiteralPath $PSScriptRoot

# Make sure this is a git repo
git rev-parse --is-inside-work-tree *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "Not a git repository: $PSScriptRoot" -ForegroundColor Red
    exit 1
}

# Commit only if something changed
$changes = git status --porcelain
if (-not $changes) {
    Write-Host "Nothing to commit - pushing any unpushed commits and tags." -ForegroundColor Yellow
} else {
    Write-Host "Changes:" -ForegroundColor Cyan
    git status --short
    Write-Host ""

    # Get a non-blank commit message
    while ([string]::IsNullOrWhiteSpace($Message)) {
        $Message = Read-Host "Commit message (Ctrl+C to cancel)"
    }

    git add -A
    if ($LASTEXITCODE -ne 0) { Write-Host "git add failed." -ForegroundColor Red; exit 1 }

    git commit -m $Message
    if ($LASTEXITCODE -ne 0) { Write-Host "git commit failed." -ForegroundColor Red; exit 1 }
}

# Push the branch; set upstream on first push of a new branch
git rev-parse --abbrev-ref --symbolic-full-name '@{u}' *> $null
if ($LASTEXITCODE -ne 0) {
    git push -u origin HEAD
} else {
    git push
}
if ($LASTEXITCODE -ne 0) { Write-Host "git push failed." -ForegroundColor Red; exit 1 }

# Push all tags (per-shade rollback points). Tags already on GitHub are skipped.
git push origin --tags
if ($LASTEXITCODE -ne 0) { Write-Host "git push --tags failed." -ForegroundColor Red; exit 1 }

Write-Host "Done." -ForegroundColor Green
