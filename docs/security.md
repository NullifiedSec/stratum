# Alpha security and integrity review

Scope: privileged provisioning, manifest parsing, loop and device-mapper identity checks, filesystem initialization and close/reopen. This is a source review and targeted regression testing, not an independent security audit.

## Release fixes

- Reject direct symlink aliases on create, in addition to checking resolved directory ownership and permissions.
- Verify the formatter's containing directory before executing the fixed root-owned formatter.
- Reject device-mapper response offsets outside the expected header and alignment boundaries.
- Do not make the allocation-reservation check a prerequisite for close; file identity, size and active mapping verification still apply.

## Remaining limitations

- Native operations assume a trusted administrator, trusted kernel, device nodes and backing filesystems. Checks are not fully descriptor-anchored against concurrent privileged path or mount changes.
- A root-owned path is not proof that the intended disk is mounted. Confirm device identity before creating or reopening.
- Missing or replaced backing files can prevent close; do not force-remove a mounted mapping. Investigate as an administrator.
- File tags guard against accidental mix-ups, not hostile root or deliberately cloned metadata.
- Preallocation and Btrfs NOCOW do not guarantee future allocation, especially with snapshots or sharing.
- Kernel status and writethrough do not establish end-to-end durability. Sudden physical power loss and physical SSD failure have not been tested.
- No automatic recovery, background daemon, elevated unprivileged interface or boot integration is provided.

The alpha is for disposable data on dedicated test storage only.
