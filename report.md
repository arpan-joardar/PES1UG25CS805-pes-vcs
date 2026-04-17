# PES-VCS Lab Report

Student Name: Arpan Joardar

SRN: PES1UG25CS805

## Implementation Summary

The required functionality was completed in the four implementation files:

- `object.c`: object write/read with content-addressable storage, directory sharding, atomic writes, and integrity verification
- `tree.c`: recursive tree construction from the staged index
- `index.c`: index load/save/add with sorted atomic writes
- `commit.c`: commit creation, parent linking, serialization, and HEAD updates

Verification completed successfully with `./test_objects`, `./test_tree`, and `make test-integration`.

Runtime author used for commit screenshots:

`Arpan Joardar <pes@PES1UG25CS805>`

## Phase 1: Object Storage Foundation

### Screenshot 1A: `./test_objects`

![Screenshot 1A](evidence/1A.png){ width=92% }

### Screenshot 1B: Sharded object storage

![Screenshot 1B](evidence/1B.png){ width=92% }

## Phase 2: Tree Objects

### Screenshot 2A: `./test_tree`

![Screenshot 2A](evidence/2A.png){ width=92% }

### Screenshot 2B: Raw tree object (`xxd`)

![Screenshot 2B](evidence/2B.png){ width=92% }

## Phase 3: Index (Staging Area)

### Screenshot 3A: `pes init` -> `pes add` -> `pes status`

![Screenshot 3A](evidence/3A.png){ width=92% }

### Screenshot 3B: `.pes/index`

![Screenshot 3B](evidence/3B.png){ width=92% }

## Phase 4: Commits and History

### Screenshot 4A: `pes log`

![Screenshot 4A](evidence/4A.png){ width=92% }

### Screenshot 4B: `.pes` object growth

![Screenshot 4B](evidence/4B.png){ width=92% }

### Screenshot 4C: `refs/heads/main` and `HEAD`

![Screenshot 4C](evidence/4C.png){ width=92% }

## Final Integration Test

![Final Integration Test](evidence/FINAL.png){ width=92% }

Verification summary:

- `./test_objects`: all Phase 1 tests passed
- `./test_tree`: all Phase 2 tests passed
- `make test-integration`: completed successfully end-to-end

## Analysis Answers

### Q5.1

To implement `pes checkout <branch>`, I would first read `.pes/HEAD` and resolve the current branch or detached commit. Then I would read `.pes/refs/heads/<branch>` to get the target commit hash and load the target commit's root tree from the object store. After that, I would update the working directory so that tracked files exactly match the target tree: create missing directories, write target blobs to disk, update executable bits, and delete tracked files that no longer exist in the target snapshot. Finally, I would rewrite `.pes/index` so that it matches the checked-out tree and update `.pes/HEAD` to `ref: refs/heads/<branch>`.

The difficult part is that checkout is not just a ref update. It must safely transform the working directory from one tree to another while handling nested directories, deletes, permission changes, untracked files, and interrupted operations without losing user data.

### Q5.2

Using only the index and object store, I would detect checkout conflicts in two steps. First, for every path in the index, compare the working file's metadata with the indexed metadata. If the metadata changed, hash the current file contents and compare that hash to the blob hash stored in the index; if the hashes differ, the file has uncommitted changes. Second, compare the current branch tree and the target branch tree path-by-path. If a file is dirty in the working directory and that same path would change when moving to the target branch, checkout must refuse because the branch switch would overwrite local work.

This avoids false positives from metadata-only changes and uses the object store as the ground truth for both the currently staged snapshot and the target branch snapshot.

### Q5.3

In detached HEAD state, HEAD points directly to a commit hash instead of to a branch file. New commits can still be created, but the new history is reachable only through the detached HEAD position. If the user later checks out a branch, those commits may become unreachable because no branch name refers to them.

The user can recover them by creating a branch that points to the detached commit before leaving that state, for example by writing a new file under `.pes/refs/heads/`. In a full Git implementation, reflog entries would also help recover those commits after the fact.

### Q6.1

Garbage collection can use a mark-and-sweep algorithm. Start from every branch tip in `.pes/refs/heads/` and from HEAD if it is detached. Traverse every reachable commit, mark that commit hash, then follow its tree pointer and parent pointer. For each reachable tree, recursively mark child trees and blobs. Store all reachable hashes in a hash set so membership checks are O(1). After marking is complete, scan `.pes/objects/` and delete every object whose hash is not in the reachable set.

For a repository with 100,000 commits and 50 branches, the traversal is not 50 times 100,000 unless the histories are completely unrelated. In the common case, most history is shared, so the walk is roughly proportional to the number of unique reachable commits plus their trees and blobs. That means at least around 100,000 commits and 100,000 root trees, and potentially many more subtree/blob objects depending on how much content changed over time.

### Q6.2

Running GC concurrently with commit creation is dangerous because commit creation writes objects before the branch ref is updated. A race can happen like this: a commit operation writes a new blob, then a new tree, then a new commit object, but has not updated `.pes/refs/heads/main` yet. If GC starts in that window, it marks reachable objects from the existing refs, does not see the brand-new objects, and deletes them as garbage. The commit operation then updates the branch ref to point at a commit whose tree or blobs are already gone, leaving the repository corrupted.

Real Git avoids this with locking, conservative pruning rules, and grace periods for recent objects. It does not aggressively delete objects that may have been created very recently but are not yet visible from a reference.
