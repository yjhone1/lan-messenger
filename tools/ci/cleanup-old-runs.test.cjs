// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const cleanup = require('./cleanup-old-runs.cjs');
const clone = value => structuredClone(value);

function fixture(count = 3) {
  const version = '1.4.0.17', sha = 'a'.repeat(40);
  const context = { eventName: 'push', ref: 'refs/heads/master', sha, runId: 500,
    repo: { owner: 'fixture', repo: 'messenger' } };
  const current = { id: 500, head_sha: sha, event: 'push', status: 'in_progress',
    created_at: '2026-12-18T10:00:00Z', run_started_at: '2026-12-18T10:00:01Z',
    repository: { full_name: 'fixture/messenger' } };
  const names = [`lmc-${version}-win-setup.exe`, `lmc-${version}-win32.exe`,
    `lmc-${version}-win64.exe`, 'lan-messenger-windows-x64.zip', 'lan-messenger-windows-x86.zip'];
  let latest = { id: 1000, tag_name: `v${version}`, target_commitish: sha, draft: false,
    prerelease: false, published_at: '2026-12-18T10:10:00Z',
    assets: names.map((name, index) => ({ id: index + 1, name, state: 'uploaded', size: 100 })) };
  const runs = new Map([[500, current]]);
  for(let id = 1; id <= count; ++id) runs.set(id, { id, status: 'completed',
    conclusion: id % 2 ? 'success' : 'failure', created_at: '2026-12-17T00:00:00Z' });
  const jobs = [{ name: 'Package Universal 32/64-bit & Win7 Installers', conclusion: 'success',
    steps: [{ name: 'Publish GitHub Release', conclusion: 'success' }] }];
  const calls = [], deleted = [], cancelled = [], warnings = [];
  let ref = { type: 'commit', sha };
  const state = { context, version, current, runs, jobs, calls, deleted, cancelled, warnings,
    latest: () => latest, setLatest: value => { latest = value; }, setRef: value => { ref = value; },
    onReadLatest: undefined, onReadRun: undefined, onDelete: undefined, keepActive: false };
  const checkRepo = args => { assert.equal(args.owner, 'fixture'); assert.equal(args.repo, 'messenger'); };
  const api = (name, fn) => async args => { checkRepo(args); calls.push([name, args]); return fn(args); };
  const listJobs = api('jobs', () => ({ data: { jobs: clone(jobs) } }));
  state.github = { paginate: async (fn, args) => (await fn(args)).data.jobs, rest: {
    repos: { getLatestRelease: api('latest', () => { state.onReadLatest?.(); return { data: clone(latest) }; }) },
    git: { getRef: api('ref', () => ({ data: { object: clone(ref) } })),
      getTag: api('tag', () => ({ data: { object: { type: 'commit', sha } } })) },
    actions: {
      getWorkflowRun: api('get', args => {
        state.onReadRun?.(args.run_id);
        if(!runs.has(args.run_id)) throw Object.assign(new Error('gone'), { status: 404 });
        return { data: clone(runs.get(args.run_id)) };
      }),
      listJobsForWorkflowRun: listJobs,
      listWorkflowRunsForRepo: api('list', args => ({ data: { workflow_runs:
        [...runs.values()].sort((a, b) => b.id - a.id).slice((args.page - 1) * 100, args.page * 100).map(clone) } })),
      cancelWorkflowRun: api('cancel', args => { cancelled.push(args.run_id);
        if(!state.keepActive) runs.get(args.run_id).status = 'completed'; return {}; }),
      deleteWorkflowRun: api('delete', args => { state.onDelete?.(args.run_id);
        assert.notEqual(args.run_id, context.runId); assert.equal(runs.get(args.run_id).status, 'completed');
        deleted.push(args.run_id); runs.delete(args.run_id); return { status: 204 }; })
    }
  } };
  state.invoke = () => cleanup({ github: state.github, context, version: state.version,
    core: { info() {}, warning: message => warnings.push(message) }, wait: async () => {} });
  return state;
}

test('keeps the deployment, deletes older runs of every conclusion, never mutates Releases', async () => {
  const f = fixture(); const before = clone(f.latest());
  const result = await f.invoke();
  assert.deepEqual([...result.deleted].sort(), [1, 2, 3]);
  assert.deepEqual([...f.runs.keys()], [500]); assert.deepEqual(f.latest(), before);
  assert.ok(f.calls.every(([name]) => ['get','jobs','latest','ref','tag','list','delete','cancel'].includes(name)));
});
test('collects all pages before mutation', async () => {
  const f = fixture(205); await f.invoke();
  assert.equal(f.deleted.length, 205);
  assert.deepEqual(f.calls.filter(([name]) => name === 'list').map(([, args]) => args.page), [1, 2, 3]);
  assert.ok(f.calls.findLastIndex(([name]) => name === 'list') < f.calls.findIndex(([name]) => name === 'delete'));
});
for(const event of ['pull_request', 'workflow_run', 'schedule']) test(`never cleans ${event} runs`, async () => {
  const f = fixture(); f.context.eventName = event;
  assert.ok((await f.invoke()).skipped); assert.equal(f.calls.length, 0);
});
test('rejects untrusted refs and invalid versions before making requests', async () => {
  const f = fixture(); f.context.ref = 'refs/heads/topic'; await f.invoke(); assert.equal(f.calls.length, 0);
  f.context.ref = 'refs/heads/master'; f.version = 'bad-version'; await f.invoke(); assert.equal(f.calls.length, 0);
});
for(const conclusion of ['failure','cancelled','skipped']) test(`no deletion after ${conclusion} publication`, async () => {
  const f = fixture(); f.jobs[0].steps[0].conclusion = conclusion;
  assert.ok((await f.invoke()).skipped); assert.deepEqual(f.deleted, []); assert.deepEqual(f.cancelled, []);
});
test('a failed packaging job cannot authorize cleanup', async () => {
  const f = fixture(); f.jobs[0].conclusion = 'failure'; await f.invoke(); assert.deepEqual(f.deleted, []);
});
for(const change of ['missing','empty','uploading','draft','prerelease','wrong-tag','old-publication','wrong-commit'])
  test(`rejects release state: ${change}`, async () => {
    const f = fixture(), r = f.latest();
    if(change === 'missing') r.assets.pop();
    if(change === 'empty') r.assets[0].size = 0;
    if(change === 'uploading') r.assets[0].state = 'new';
    if(change === 'draft') r.draft = true;
    if(change === 'prerelease') r.prerelease = true;
    if(change === 'wrong-tag') r.tag_name = 'v1.4.0.16';
    if(change === 'old-publication') r.published_at = '2026-12-17T00:00:00Z';
    if(change === 'wrong-commit') r.target_commitish = 'b'.repeat(40);
    assert.ok((await f.invoke()).skipped); assert.equal(f.deleted.length, 0);
  });
test('checks the tag commit and supports annotated tags', async () => {
  const f = fixture(); f.setRef({ type: 'commit', sha: 'b'.repeat(40) });
  assert.ok((await f.invoke()).skipped); assert.equal(f.deleted.length, 0);
  f.setRef({ type: 'tag', sha: 'c'.repeat(40) }); await f.invoke(); assert.equal(f.deleted.length, 3);
});
test('does not delete newer runs or malformed entries', async () => {
  const f = fixture();
  f.runs.set(600, { id: 600, status: 'in_progress', created_at: '2026-12-18T10:05:00Z' });
  f.runs.set(4, { id: 4, status: 'completed', created_at: '2026-12-18T10:06:00Z' });
  f.runs.set(5, { id: 5, status: 'completed', created_at: 'invalid' });
  await f.invoke(); assert.ok(f.runs.has(600)); assert.ok(f.runs.has(4)); assert.ok(f.runs.has(5));
  assert.deepEqual(f.cancelled, []);
});
test('cancels only older active runs and waits for completion', async () => {
  const f = fixture(); f.runs.get(2).status = 'in_progress';
  await f.invoke(); assert.deepEqual(f.cancelled, [2]); assert.ok(f.deleted.includes(2));
});
test('retains an older run if cancellation does not finish within the limit', async () => {
  const f = fixture(); f.runs.get(2).status = 'in_progress'; f.keepActive = true;
  const result = await f.invoke(); assert.deepEqual(result.retained, [2]); assert.ok(!f.deleted.includes(2));
});
test('stops when another release becomes latest during cleanup', async () => {
  const f = fixture(); f.onDelete = () => { f.latest().id = 2000; };
  const result = await f.invoke(); assert.equal(f.deleted.length, 1); assert.ok(result.skipped);
});
test('stops if uploaded assets change during cleanup', async () => {
  const f = fixture(); f.onDelete = () => { f.latest().assets[0].size += 1; };
  const result = await f.invoke(); assert.equal(f.deleted.length, 1); assert.ok(result.skipped);
});
test('does not continue deleting after an authorization error', async () => {
  const f = fixture(); f.onDelete = () => { throw Object.assign(new Error('denied'), { status: 403 }); };
  await assert.rejects(f.invoke(), /denied/); assert.equal(f.deleted.length, 0);
});
test('workflow grants delete permission only to the post-publication job', () => {
  const yaml = fs.readFileSync(path.join(__dirname, '../../.github/workflows/windows-release.yml'), 'utf8');
  const cleanupJob = yaml.slice(yaml.indexOf('\n  cleanup-old-runs:'));
  assert.match(cleanupJob, /needs: \[build-win64, build-win32, package-universal\]/);
  assert.match(cleanupJob, /contents: read\s+actions: write/);
  assert.match(cleanupJob, /github\.event_name == 'push' \|\| github\.event_name == 'workflow_dispatch'/);
  assert.equal((yaml.match(/actions: write/g) || []).length, 1);
  assert.match(yaml, /needs: \[build-win64, build-win32, test-release-cleanup\]/);
});
