// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';

const pause = ms => new Promise(resolve => setTimeout(resolve, ms));
const validId = id => Number.isSafeInteger(id) && id > 0;
const time = value => Date.parse(value);
const packageJobName = 'Package Universal 32/64-bit & Win7 Installers';

// This module only reads Releases/tags. Its only mutations target Actions runs.
module.exports = async function cleanupOldRuns({ github, context, core, version, wait = pause }) {
  const result = { deleted: [], retained: [], skipped: '' };
  const skip = reason => { result.skipped = reason; core.info(reason); return result; };
  if(!['push', 'workflow_dispatch'].includes(context.eventName)) return skip('Not a release event.');
  if(!/^\d+\.\d+\.\d+(?:\.(?:pr)?\d+)?$/.test(version || '')) return skip('Invalid release version.');
  const tag = `v${version}`;
  if(!['refs/heads/master', 'refs/heads/main', `refs/tags/${tag}`].includes(context.ref))
    return skip('Not a release ref.');
  if(!validId(context.runId) || !/^[a-f0-9]{40}$/.test(context.sha)) return skip('Invalid run identity.');
  const repo = { owner: context.repo.owner, repo: context.repo.repo };
  const { data: current } = await github.rest.actions.getWorkflowRun({ ...repo, run_id: context.runId });
  if(current.id !== context.runId || current.head_sha !== context.sha || current.event !== context.eventName ||
     current.repository?.full_name !== `${repo.owner}/${repo.repo}` || !Number.isFinite(time(current.created_at)))
    return skip('Run identity does not match.');
  const jobs = await github.paginate(github.rest.actions.listJobsForWorkflowRun,
    { ...repo, run_id: context.runId, filter: 'latest', per_page: 100 });
  if(!jobs.some(job => job.name === packageJobName && job.conclusion === 'success' &&
      job.steps?.some(step => step.name === 'Publish GitHub Release' && step.conclusion === 'success')))
    return skip('Release publication did not succeed.');

  const required = [`lmc-${version}-win-setup.exe`, `lmc-${version}-win32.exe`,
    `lmc-${version}-win64.exe`, 'lan-messenger-windows-x64.zip', 'lan-messenger-windows-x86.zip'];
  const { data: release } = await github.rest.repos.getLatestRelease(repo);
  const published = time(release.published_at);
  const started = time(current.run_started_at || current.created_at);
  if(!validId(release.id) || release.tag_name !== tag || release.target_commitish !== context.sha ||
     release.draft !== false || release.prerelease !== false || !Number.isFinite(published) ||
     !Number.isFinite(started) || published < started ||
     !required.every(name => release.assets?.some(asset => asset.name === name && validId(asset.id) &&
       asset.state === 'uploaded' && Number.isSafeInteger(asset.size) && asset.size > 0)))
    return skip('Latest release or required assets do not match this new deployment.');
  const fingerprint = value => JSON.stringify({ id: value.id, tag: value.tag_name,
    target: value.target_commitish, draft: value.draft, prerelease: value.prerelease,
    published: value.published_at, assets: (value.assets || []).map(a =>
      [a.id, a.name, a.size, a.state, a.digest || '']).sort((a, b) => a[0] - b[0]) });
  const original = fingerprint(release);
  const matchesLatest = async () => {
    const { data: latest } = await github.rest.repos.getLatestRelease(repo);
    if(fingerprint(latest) !== original) return false;
    let { data: ref } = await github.rest.git.getRef({ ...repo, ref: `tags/${tag}` });
    let object = ref.object;
    for(let depth = 0; object?.type === 'tag' && depth < 4; ++depth) {
      const response = await github.rest.git.getTag({ ...repo, tag_sha: object.sha });
      object = response.data.object;
    }
    return object?.type === 'commit' && object.sha === context.sha;
  };
  if(!await matchesLatest()) return skip('Release tag does not match this deployment.');
  const older = run => validId(run.id) && run.id < current.id &&
    Number.isFinite(time(run.created_at)) && time(run.created_at) <= time(current.created_at);

  // Collect every page before deleting, so deletions cannot shift page boundaries.
  const candidates = new Map();
  for(let page = 1; ; ++page) {
    if(page > 1000) throw new Error('Run listing exceeded the pagination safety limit.');
    const { data } = await github.rest.actions.listWorkflowRunsForRepo({ ...repo, per_page: 100, page });
    for(const run of data.workflow_runs) if(older(run)) candidates.set(run.id, run);
    if(data.workflow_runs.length < 100) break;
  }
  for(const candidate of candidates.values()) {
    if(!await matchesLatest()) return skip('Latest release changed; remaining cleanup stopped.');
    try {
      let { data: run } = await github.rest.actions.getWorkflowRun({ ...repo, run_id: candidate.id });
      if(!older(run)) { result.retained.push(candidate.id); continue; }
      if(run.status !== 'completed') {
        if(!await matchesLatest()) return skip('Latest release changed; remaining cleanup stopped.');
        try { await github.rest.actions.cancelWorkflowRun({ ...repo, run_id: run.id }); }
        catch(error) { if(error.status !== 409) throw error; }
        for(let attempt = 0; run.status !== 'completed' && attempt < 12; ++attempt) {
          await wait(5000);
          ({ data: run } = await github.rest.actions.getWorkflowRun({ ...repo, run_id: candidate.id }));
        }
      }
      if(run.status !== 'completed' || !older(run)) {
        result.retained.push(candidate.id); core.warning(`Run ${candidate.id} is still active; retained.`); continue;
      }
      if(!await matchesLatest()) return skip('Latest release changed; remaining cleanup stopped.');
      await github.rest.actions.deleteWorkflowRun({ ...repo, run_id: run.id });
      result.deleted.push(run.id);
      core.info(`Deleted earlier Actions run ${run.id}.`);
    } catch(error) {
      if(error.status === 404) continue; // Another cleanup already removed it.
      result.retained.push(candidate.id);
      if([401, 403, 429].includes(error.status)) throw error;
      core.warning(`Run ${candidate.id} could not be removed (HTTP ${error.status || 'unknown'}).`);
    }
  }
  if(!await matchesLatest()) core.warning('Latest release changed after cleanup; no release data was modified.');
  core.info(`Actions cleanup: ${result.deleted.length} deleted, ${result.retained.length} retained.`);
  return result;
};
