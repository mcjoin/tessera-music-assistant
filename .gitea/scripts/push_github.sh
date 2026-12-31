#!/usr/bin/env bash
# Push the commit of a release tag to GitHub, as main and as the tag. Never forced: when GitHub has commits this
# repository lacks, the push stops.
set -euo pipefail
tag=$1
[[ "$tag" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "::error::$tag is not a full release"; exit 1; }
[ -n "${GH_REPO:-}" ] || { echo "::error::the variable GH_REPO (owner/name) is missing"; exit 1; }
url=${GH_URL:-git@github.com:$GH_REPO.git}
git merge-base --is-ancestor "$tag^{commit}" refs/remotes/origin/main || {
  echo "::error::$tag is not on main"; exit 1; }
if [ -z "${GH_URL:-}" ]; then
  [ -n "${GH_DEPLOY_KEY:-}" ] || { echo "::error::the secret GH_DEPLOY_KEY is missing"; exit 1; }
  tmp=$(mktemp -d)
  trap 'rm -rf "$tmp"' EXIT
  (umask 077; printf '%s\n' "$GH_DEPLOY_KEY" | tr -d '\r' > "$tmp/key")
  # GitHub's own host key, as https://api.github.com/meta lists it.
  echo 'github.com ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIOMqqnkVzrm0SdG6UOoqKLsabgH5C9okWi0dh2l9GKJl' > "$tmp/hosts"
  export GIT_SSH_COMMAND="ssh -i $tmp/key -o IdentitiesOnly=yes -o UserKnownHostsFile=$tmp/hosts -o StrictHostKeyChecking=yes"
fi
git push --atomic "$url" "$tag^{commit}:refs/heads/main" "refs/tags/$tag:refs/tags/$tag"
echo "$tag is on GitHub: $GH_REPO"
