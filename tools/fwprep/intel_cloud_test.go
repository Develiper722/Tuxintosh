// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"bytes"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"reflect"
	"testing"

	"github.com/blacktop/go-plist"
	"golang.org/x/sys/unix"
)

type cloudFixture struct {
	root, cache, backup string
	old, stock          map[string]any
	original            os.FileInfo
	before              []byte
}

func cloudWrite(t *testing.T, name string, job any) {
	t.Helper()
	b, err := plist.Marshal(job, plist.BinaryFormat)
	if err != nil {
		t.Fatal(err)
	}
	if err = os.WriteFile(name, b, 0644); err != nil {
		t.Fatal(err)
	}
}

func cloudTestRoot(t *testing.T) cloudFixture {
	t.Helper()
	root := filepath.Join(t.TempDir(), "guest")
	base := filepath.Join(root, "System/Library")
	for _, dir := range []string{"xpc", "LaunchAgents", "LaunchAgents.orig", "LaunchDaemons", "LaunchDaemons.orig"} {
		if err := os.MkdirAll(filepath.Join(base, dir), 0700); err != nil {
			t.Fatal(err)
		}
	}
	cache := filepath.Join(base, "xpc/launchd.plist")
	keep := map[string]any{"Label": "com.apple.accountsd", "MachServices": map[string]any{"com.apple.accountsd.accountmanager": true}}
	old := map[string]any{"/System/Library/LaunchAgents/com.apple.accountsd.plist": keep, "/System/Library/LaunchDaemons/com.apple.metadata.mds.plist": map[string]any{"Label": "com.apple.metadata.mds", "Untouched": true}}
	stock := map[string]any{"/System/Library/LaunchAgents/com.apple.itunescloudd.plist": map[string]any{"Label": "com.apple.itunescloudd"}}
	for _, s := range cloudJobs {
		args := []any{s.program}
		if s.label == "com.apple.cloudd" && s.domain == "LaunchDaemons" {
			args = append(args, "--system")
		}
		job := map[string]any{"Label": s.label, "ProgramArguments": args, "MachServices": map[string]any{s.service: true}, "Disabled": false, "LaunchEvents": map[string]any{"example": map[string]any{"regression": true}}}
		if s.label == "com.apple.apsd" {
			job["KeepAlive"] = map[string]any{"PathState": map[string]any{"file": true}}
			job["RunAtLoad"] = true
		}
		stock[s.path()] = job
		cloudWrite(t, filepath.Join(base, s.domain+".orig", s.name()), job)
	}
	cloudWrite(t, cache, map[string]any{"LaunchDaemons": old, "preserved": true})
	cloudWrite(t, cache+".orig", map[string]any{"LaunchDaemons": stock})
	info, err := os.Stat(cache)
	if err != nil {
		t.Fatal(err)
	}
	return cloudFixture{root, cache, root + ".icloud-backup", old, stock, info, powerRead(t, cache)}
}

func (f cloudFixture) change(rollback bool) error {
	op := "-apply"
	if rollback {
		op = "-rollback"
	}
	return cloudJobsCmd([]string{"--root", f.root, op})
}

func (f cloudFixture) verify(t *testing.T, applied bool) {
	t.Helper()
	data := powerRead(t, f.cache)
	info, err := os.Stat(f.cache)
	if err != nil {
		t.Fatal(err)
	}
	if info.Mode() != f.original.Mode() || os.SameFile(f.original, info) == applied {
		t.Fatal("wrong inode or mode")
	}
	doc, jobs, err := powerDocument(data)
	if err != nil || doc["preserved"] != true {
		t.Fatal("lost launchd fields", err)
	}
	if !applied && !bytes.Equal(data, f.before) {
		t.Fatal("did not restore exact launchd cache")
	}
	for _, s := range cloudJobs {
		path := filepath.Join(f.root, s.path())
		if !applied {
			if _, err := os.Lstat(path); !errors.Is(err, os.ErrNotExist) {
				t.Fatal("job persisted", path)
			}
			continue
		}
		var job map[string]any
		if _, err := plist.Unmarshal(powerRead(t, path), &job); err != nil || !reflect.DeepEqual(job, jobs[s.path()]) {
			t.Fatal("file differs from cache", s.path())
		}
		if job["Disabled"] != false || job["LaunchEvents"] == nil || job["RunAtLoad"] != nil || job["KeepAlive"] != nil {
			t.Fatal("activation semantics", s.path())
		}
		if job["MachServices"].(map[string]any)[s.service] != true {
			t.Fatal("missing service", s.service)
		}
		delete(jobs, s.path())
	}
	if !reflect.DeepEqual(f.old, jobs) {
		t.Fatal("unrelated jobs changed")
	}
}

func TestCloudJobsRoundTrip(t *testing.T) {
	f := cloudTestRoot(t)
	for _, undo := range []bool{false, false, true, true, false, true} {
		if err := f.change(undo); err != nil {
			t.Fatal(err)
		}
		f.verify(t, !undo)
	}
}

func TestCloudJobsMetadata(t *testing.T) {
	f := cloudTestRoot(t)
	spec := cloudJobs[1]
	attrs := map[string][]byte{"user.idroid.owner": {0, 0, 0, 0, 0, 0, 0, 0}, "user.idroid.mode": {36, 1}, "user.idroid.flags": {1, 0, 0, 0}}
	for _, file := range []string{f.cache, filepath.Join(f.root, "System/Library", spec.domain+".orig", spec.name())} {
		for k, want := range attrs {
			if err := unix.Setxattr(file, k, want, 0); errors.Is(err, unix.ENOTSUP) {
				t.Skip("no extended attributes")
			} else if err != nil {
				t.Fatal(err)
			}
		}
		if err := os.Chmod(file, 0444); err != nil {
			t.Fatal(err)
		}
	}
	if err := f.change(false); err != nil {
		t.Fatal(err)
	}
	for _, file := range []string{f.cache, filepath.Join(f.root, spec.path())} {
		if info, err := os.Stat(file); err != nil || info.Mode().Perm() != 0444 {
			t.Fatal("lost mode")
		}
		for k, want := range attrs {
			b := make([]byte, len(want))
			if n, err := unix.Getxattr(file, k, b); err != nil || n != len(want) || !bytes.Equal(b, want) {
				t.Fatal("lost attribute", k, err)
			}
		}
	}
	if err := f.change(true); err != nil {
		t.Fatal(err)
	}
}

func TestCloudJobsRefusesUnexpectedInputs(t *testing.T) {
	for _, mode := range []string{"wrong-domain", "disabled", "bad-program", "disk-mismatch", "existing-file", "duplicate-label", "duplicate-service", "linked-file", "linked-dir", "inside-root", "root-locked", "ambiguous-action"} {
		t.Run(mode, func(t *testing.T) {
			f := cloudTestRoot(t)
			spec := cloudJobs[0]
			orig := filepath.Join(f.root, "System/Library", spec.domain+".orig", spec.name())
			stock := f.stock[spec.path()].(map[string]any)
			var err error
			switch mode {
			case "wrong-domain", "disabled", "bad-program":
				if mode == "wrong-domain" {
					stock["ProgramArguments"] = []any{spec.program}
				} else if mode == "disabled" {
					stock["Disabled"] = true
				} else {
					stock["ProgramArguments"] = []any{"/bin/not-cloud", "--system"}
				}
				cloudWrite(t, orig, stock)
				cloudWrite(t, f.cache+".orig", map[string]any{"LaunchDaemons": f.stock})
			case "disk-mismatch":
				cloudWrite(t, orig, map[string]any{"Label": "missing"})
			case "existing-file":
				cloudWrite(t, filepath.Join(f.root, spec.path()), stock)
			case "duplicate-label", "duplicate-service":
				provider := map[string]any{"Label": spec.label}
				if mode == "duplicate-service" {
					provider = map[string]any{"Label": "other", "MachServices": map[string]any{spec.service: true}}
				}
				f.old["/System/Cryptexes/App/System/Library/LaunchDaemons/duplicate.plist"] = provider
				cloudWrite(t, f.cache, map[string]any{"LaunchDaemons": f.old})
			case "linked-file":
				err = os.Symlink(orig, filepath.Join(f.root, spec.path()))
			case "linked-dir":
				dir := filepath.Join(f.root, "System/Library/LaunchAgents")
				if e := os.Remove(dir); e != nil {
					t.Fatal(e)
				}
				err = os.Symlink(dir+".orig", dir)
			case "inside-root":
				f.backup = filepath.Join(f.root, "backup")
			case "root-locked":
				v, e := os.Open(f.root)
				if e != nil {
					t.Fatal(e)
				}
				defer v.Close()
				err = unix.Flock(int(v.Fd()), unix.LOCK_EX|unix.LOCK_NB)
			case "ambiguous-action":
				if cloudJobsCmd([]string{"-root", f.root, "-apply", "-rollback"}) == nil {
					t.Fatal("accepted ambiguous action")
				}
				return
			}
			if err != nil {
				t.Fatal(err)
			}
			before := powerRead(t, f.cache)
			if err := exchangeCloudJobs(f.root, f.backup, false, unix.Renameat2); err == nil {
				t.Fatal("accepted invalid input")
			}
			if !bytes.Equal(before, powerRead(t, f.cache)) {
				t.Fatal("cache changed on error")
			}
		})
	}
}

func TestCloudJobsCompensatesEveryRename(t *testing.T) {
	for _, undo := range []bool{false, true} {
		for i := 1; i <= len(cloudJobs)+1; i++ {
			t.Run(fmt.Sprintf("rollback_%v_failure_%d", undo, i), func(t *testing.T) {
				f := cloudTestRoot(t)
				if undo {
					if err := f.change(false); err != nil {
						t.Fatal(err)
					}
				}
				n := 0
				rename := func(a int, b string, c int, d string, e uint) error {
					n++
					if n == i {
						return unix.EIO
					}
					return unix.Renameat2(a, b, c, d, e)
				}
				if err := exchangeCloudJobs(f.root, f.backup, undo, rename); !errors.Is(err, unix.EIO) {
					t.Fatal("missing error", err)
				}
				f.verify(t, undo)
				if err := f.change(undo); err != nil {
					t.Fatal(err)
				}
				f.verify(t, !undo)
			})
		}
	}
}

func TestCloudJobsRefusesRollbackAfterChanges(t *testing.T) {
	for _, target := range []string{"cache", "active", "saved", "stock"} {
		t.Run(target, func(t *testing.T) {
			f := cloudTestRoot(t)
			if err := f.change(false); err != nil {
				t.Fatal(err)
			}
			changed := map[string]string{"cache": f.cache, "saved": filepath.Join(f.backup, powerCacheName), "active": filepath.Join(f.root, cloudJobs[3].path()), "stock": f.cache + ".orig"}[target]
			if err := os.WriteFile(changed, []byte("another update"), 0600); err != nil {
				t.Fatal(err)
			}
			before := powerRead(t, f.cache)
			if err := f.change(true); err == nil {
				t.Fatal("accepted modified file")
			}
			if !bytes.Equal(before, powerRead(t, f.cache)) || string(powerRead(t, changed)) != "another update" {
				t.Fatal("overwrote another update")
			}
		})
	}
}
