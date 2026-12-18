/*
This file is part of Spindle.  For copyright information see the COPYRIGHT
file in the top level directory, or at
https://github.com/hpc/Spindle/blob/master/COPYRIGHT

This program is free software; you can redistribute it and/or modify it under
the terms of the GNU Lesser General Public License (as published by the Free Software
Foundation) version 2.1 dated February 1999.  This program is distributed in the
hope that it will be useful, but WITHOUT ANY WARRANTY; without even the IMPLIED
WARRANTY OF MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the terms
and conditions of the GNU Lesser General Public License for more details.  You should
have received a copy of the GNU Lesser General Public License along with this
program; if not, write to the Free Software Foundation, Inc., 59 Temple
Place, Suite 330, Boston, MA 02111-1307 USA
*/

/*
OVERVIEW

spindle-config-helper prints a spindle.conf for the environment it is run in.  It is meant to be
run as an MPI program on two or more nodes, as the user, in the shell Spindle will later run in.

Flow (main() at the bottom):
   1. Read Spindle's own configuration (defaults + system and user spindle.conf), via
      gatherAllConfigInfo() from the same library the real spindle uses.
   2. parse_mounts(): read /proc/mounts once, for every filesystem question below.
   3. Every rank takes part in the ssh ring test; rank 0 checks munge.
   4. Rank 0 alone prints: generate_default_config() writes commpaths, cachepaths, python-prefix
      and local-prefix, each with comments explaining what was kept, dropped or doubted.

Principles that explain most of the code:
   * Judge what SPINDLE will see.  Paths are expanded with Spindle's own parse_location(), and
     symlinks are resolved before a path is matched to a filesystem (resolve_real_path()).
     Anything else makes the helper bless or reject a different string than the one Spindle uses.
   * Nothing is dropped silently.  Every path left out, and every path kept with a doubt, gets a
     comment naming the path and the reason.  Severity: a NOTE for something the user never asked
     for (a compiled-in default, a discovered Python path); a WARNING for something the user did
     ask for; CRITICAL only when no usable configuration can be produced.
   * Local must be proven.  Each mount is Local, Remote or Unproven (classify_filesystem()).
     commpaths, cachepaths and local-prefix take only Local; a path under an Unproven filesystem
     or under no known mount is left out and the reason is given.  This costs performance, not
     correctness.  One exception, the root overlay rule (apply_root_overlay_rule()), is announced
     with a WARNING.
   * Test hooks.  SPINDLE_CONFIG_HELPER_MOUNTS and SPINDLE_CONFIG_HELPER_ROOT replace /proc/mounts
     and "/" so the regression tests (src/config_helper/tests) can describe machines they do not
     run on.  They are not for users.

The man page (man/spindle-config-helper.1) describes every user-visible behavior, and its
KNOWN SPINDLE BUGS / KNOWN LIMITATIONS sections list what the helper cannot fix or does not yet do.
*/

#include "config.h"
#include "config_mgr.h"
#include "parseloc.h"
#include <iostream>
#include <fstream>
#include <sstream>
#include <vector>
#include <set>
#include <map>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <limits.h>
#include <sys/statvfs.h>
#include <sys/stat.h>
#include <unistd.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <time.h>
#include <dirent.h>
#include <pwd.h>
#include <grp.h>
#include <errno.h>
#include <mpi.h>

// What we can prove about a mounted filesystem.  Spindle's caches and sockets must be node-local,
// so a filesystem is usable only if it is PROVEN local; "not known to be remote" is not enough.
//   Local    - a type that is always node-local (ext4, xfs, tmpfs, ...), or a root overlay that
//              the rule in parse_mounts() accepts.
//   Remote   - a type that is always network-backed (nfs, lustre, dvs, ...).
//   Unproven - anything else (overlay, fuse, squashfs, types never heard of).  It might be local;
//              we cannot show it.  Treating it as unusable costs performance, never correctness.
enum FsClass { FS_LOCAL, FS_REMOTE, FS_UNPROVEN };

struct MountPoint {
   std::string path;
   std::string fstype;
   std::string device;           // first field of /proc/mounts (e.g. /dev/loop0)
   std::string options;          // mount options, as in /proc/mounts
   std::string backing;          // for a loop device: the file backing it (see resolve_loop_devices())
   FsClass cls;
   bool assumed_local;           // Local only because of the root-overlay rule
   uint64_t avail_gb;

   MountPoint(const std::string& p, const std::string& fs)
      : path(p), fstype(fs), cls(FS_UNPROVEN), assumed_local(false), avail_gb(0) {}
   bool is_local() const { return cls == FS_LOCAL; }
};

// Wording for a filesystem that is not usable, shared by every message that names one.
// "a remote nfs filesystem" / "an overlay filesystem that is not shown to be node-local".
static std::string nonlocal_phrase(const MountPoint& mp)
{
   if (mp.cls == FS_REMOTE)
      return "a remote " + mp.fstype + " filesystem";
   return "a " + mp.fstype + " filesystem that is not shown to be node-local";
}

static FsClass classify_filesystem(const std::string& fstype)
{
   // Always node-local.
   static const char* local_types[] = {
      "ext2", "ext3", "ext4", "xfs", "btrfs", "zfs", "f2fs", "tmpfs", "ramfs", nullptr
   };
   // Always network-backed.  "fuse.<one of these>" is remote too (prefix match: fuse.nfs4 etc.).
   static const char* remote_types[] = {
      "nfs", "nfs4", "lustre", "gpfs", "panfs", "ceph", "glusterfs", "afs", "smbfs", "cifs",
      "dvs",
      nullptr
   };

   for (int i = 0; local_types[i]; i++)
      if (fstype == local_types[i])
         return FS_LOCAL;

   for (int i = 0; remote_types[i]; i++) {
      if (fstype == remote_types[i] ||
          fstype.find(std::string("fuse.") + remote_types[i]) == 0) {
         return FS_REMOTE;
      }
   }

   // Everything else, including overlay, fuse*, squashfs, 9p, cvmfs and types never heard of.
   // "fuseblk" is a FUSE filesystem on a block device (ntfs-3g, for example).  It is Unproven by
   // type, but resolve_block_devices() promotes it to Local if the device underneath is local and
   // visible; a plain "fuse" mount has no device to check and stays Unproven.
   return FS_UNPROVEN;
}

// Is path in /proc, /sys or /dev (other than /dev/shm)?  Such paths are not real storage, so
// analyze_path() accepts them without the existence, writability and mount checks.
//
// /dev/shm is the exception: it is an ordinary tmpfs, a common commpath, and everything BELOW it
// must be checked like any other path.  (Bug seen in review, Dec 2026: only the exact string
// "/dev/shm" was excluded, so "/dev/shm/anything" matched "/dev/" and was waved through as a
// kernel filesystem, even when it was missing or unwritable.)
static bool is_kernel_filesystem(const std::string& path)
{
   if (path == "/dev/shm" || path.find("/dev/shm/") == 0)
      return false;

   return path == "/proc" || path == "/sys" ||
          (path.find("/proc/") == 0) ||
          (path.find("/sys/") == 0) ||
          (path == "/dev" || path.find("/dev/") == 0);
}

static bool should_ignore_mount(const std::string& path, const std::string& fstype)
{
   // Ignore virtual/system filesystems
   if (fstype == "proc" || fstype == "sysfs" || fstype == "devtmpfs" ||
       fstype == "devpts" || fstype == "securityfs" || fstype == "pstore" ||
       fstype == "autofs" || fstype == "mqueue" || fstype == "hugetlbfs" ||
       fstype == "tracefs" || fstype == "debugfs" || fstype == "configfs" ||
       fstype == "fusectl" || fstype == "efivarfs" || fstype == "binfmt_misc" ||
       fstype == "rpc_pipefs" || fstype == "selinuxfs" ||
       fstype.find("cgroup") == 0 || fstype.find("bpf") == 0) {
      return true;
   }

   // Ignore system tmpfs mounts (but NOT /dev/shm which is useful)
   if (fstype == "tmpfs" && (path == "/run" || path == "/sys/fs/cgroup" ||
                              path.find("/run/") == 0 || path.find("/sys/") == 0 ||
                              (path.find("/dev/") == 0 && path != "/dev/shm"))) {
      return true;
   }

   return false;
}

static uint64_t get_available_gb(const std::string& path)
{
   struct statvfs stat;
   if (statvfs(path.c_str(), &stat) != 0) {
      return 0;
   }

   uint64_t avail_bytes = (uint64_t)stat.f_bavail * stat.f_frsize;
   return avail_bytes / (1024ULL * 1024 * 1024);
}

// /proc/mounts writes a space, tab, newline or backslash inside a field as a three-digit octal
// escape (\040, \011, \012, \134), because fields are separated by spaces.  Undo that, or a
// mount point such as "/mnt/my data" is never matched by any path (seen in review, Dec 2026: an
// NFS mount at such a path was invisible, so a directory on it was reported as local).
static std::string decode_mount_field(const std::string& field)
{
   std::string out;
   for (size_t i = 0; i < field.size(); i++) {
      if (field[i] == '\\' && i + 3 < field.size() &&
          field[i+1] >= '0' && field[i+1] <= '3' &&
          field[i+2] >= '0' && field[i+2] <= '7' &&
          field[i+3] >= '0' && field[i+3] <= '7') {
         out += (char)(((field[i+1] - '0') << 6) | ((field[i+2] - '0') << 3) | (field[i+3] - '0'));
         i += 3;
      } else {
         out += field[i];
      }
   }
   return out;
}

// The root overlay rule.  Diskless compute nodes (seen on three HPC systems) mount "/" as an
// overlay whose lower layer is the boot image (lowerdir=/sysroot or /root_ro) and whose upper
// layer is node-local RAM (upperdir=/overlay/rw on a tmpfs).  The lower layer is not visible
// from inside the running system, so it cannot be classified; refusing it would leave every
// directory that has no mount of its own (/usr/lib64, /bin, /etc, ...) out of local-prefix.
// So: an overlay mounted at "/" whose upper layer is on a Local filesystem is ASSUMED local, and
// the output says so with a WARNING (see generate_default_config()).  Any other overlay stays
// Unproven.  Known risk: a node that mounts its root image over NFS and uses a tmpfs upper layer
// would be misjudged as local; the output is user-editable.
static void apply_root_overlay_rule(std::vector<MountPoint>& mounts)
{
   for (auto& mp : mounts) {
      if (mp.path != "/" || mp.fstype != "overlay" || mp.cls == FS_LOCAL)
         continue;

      size_t pos = mp.options.find("upperdir=");
      if (pos == std::string::npos)
         continue;
      pos += 9;
      size_t end = mp.options.find(',', pos);
      std::string upper = mp.options.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
      upper = decode_mount_field(upper);

      // The mount covering the upper layer, other than this overlay itself.  (Mounts are sorted
      // longest-first, so the first match is the most specific.)
      const MountPoint *cover = nullptr;
      for (const auto& other : mounts) {
         if (&other == &mp)
            continue;
         std::string prefix = other.path;
         if (prefix.empty() || prefix.back() != '/')
            prefix += '/';
         if (upper == other.path || upper.compare(0, prefix.size(), prefix) == 0) {
            cover = &other;
            break;
         }
      }
      if (cover && cover->cls == FS_LOCAL) {
         mp.cls = FS_LOCAL;
         mp.assumed_local = true;
         mp.avail_gb = get_available_gb(mp.path);
      }
   }
}

static const MountPoint* find_mount_for_path(const std::string& resolved_path,
                                             const std::vector<MountPoint>& mounts);

// ", on device dm-1" / ", a loop device backed by FILE" / ", with overlay layer DIR": why a mount
// got a class other than its own type's.  Empty when nothing was followed.
static std::string backing_phrase(const MountPoint& mp)
{
   if (mp.backing.empty()) return "";
   if (mp.backing.compare(0, 7, "device ") == 0) return ", on " + mp.backing;
   if (mp.backing.compare(0, 6, "layer ") == 0) return ", with overlay " + mp.backing;
   return ", a loop device backed by " + mp.backing;
}

// Root of the sysfs tree.  SPINDLE_CONFIG_HELPER_SYSFS substitutes another directory (tests
// only, like SPINDLE_CONFIG_HELPER_MOUNTS) so a test can describe loop devices it does not have.
static std::string sysfs_root()
{
   const char *o = getenv("SPINDLE_CONFIG_HELPER_SYSFS");
   return (o && *o) ? o : "/sys";
}

// "/dev/loop7" -> "loop7"; "" if the device is not a loop device.
static std::string loop_name(const std::string& device)
{
   if (device.compare(0, 9, "/dev/loop") != 0 || device.size() == 9)
      return "";
   for (size_t i = 9; i < device.size(); i++)
      if (device[i] < '0' || device[i] > '9')
         return "";
   return device.substr(5);
}

// The file backing a loop device, from sysfs; "" if it cannot be read.
static std::string loop_backing_file(const std::string& name)
{
   std::ifstream in(sysfs_root() + "/block/" + name + "/loop/backing_file");
   std::string line;
   if (!std::getline(in, line))
      return "";
   return line;
}

// The class a mount really has, following loop devices.  A filesystem on a loop device lives in
// a file, so it is exactly as local as the file's filesystem, whatever its own type says: a
// squashfs image on NFS is remote, an ext4 image on NFS is remote, an image under a tmpfs is
// local.  (One system mounts its root image and 32 ROCm and PE images this way.)  A backing file
// that cannot be read, or that lies under no known mount, or a chain that loops or is too deep,
// leaves the mount Unproven.  Mounts that are not on loop devices keep their own class.
static FsClass effective_class(const MountPoint& mp, const std::vector<MountPoint>& mounts,
                               std::string& backing, int depth)
{
   std::string name = loop_name(mp.device);
   if (name.empty())
      return mp.cls;
   if (depth > 8)
      return FS_UNPROVEN;

   std::string file = loop_backing_file(name);
   if (file.empty())
      return FS_UNPROVEN;
   if (backing.empty())
      backing = file;

   const MountPoint *under = find_mount_for_path(file, mounts);
   if (!under || under == &mp)
      return FS_UNPROVEN;
   return effective_class(*under, mounts, backing, depth + 1);
}

// ---- Block devices under a Local-type filesystem ---------------------------------------------
// An xfs or ext4 filesystem is only as local as the device it sits on: on a network block device
// (nbd, rbd), or an NVMe-over-fabrics namespace, or a device-mapper volume built on those, the
// bits cross the network.  So for a mount on a /dev path we walk down to the physical devices:
//   dm-N, mdN         every device in /sys/block/<name>/slaves must be Local
//   nvmeXnY[pZ]       /sys/class/nvme/nvmeX/transport must be "pcie"; any other transport
//                     (rdma, tcp, fc) is Remote
//   nbdN, rbdN        Remote, by name
//   anything else     (sdX, vdX, mmcblk...) left as its filesystem type says; iSCSI is not
//                     detected (no collected system uses it)
// Unreadable sysfs entries leave the mount Unproven.

// mount point -> "MAJ:MIN", from /proc/self/mountinfo (SPINDLE_CONFIG_HELPER_MOUNTINFO substitutes
// a file; tests only).  /proc/mounts has no device numbers, mountinfo does.
static std::map<std::string, std::string> read_mountinfo_devnums()
{
   std::map<std::string, std::string> result;
   const char *o = getenv("SPINDLE_CONFIG_HELPER_MOUNTINFO");
   std::ifstream in((o && *o) ? o : "/proc/self/mountinfo");
   std::string line;
   while (std::getline(in, line)) {
      std::istringstream iss(line);
      std::string id, parent, majmin, root, point;
      if (!(iss >> id >> parent >> majmin >> root >> point))
         continue;
      result[decode_mount_field(point)] = majmin;   // later lines shadow earlier ones
   }
   return result;
}

static std::string read_first_line(const std::string& file)
{
   std::ifstream in(file);
   std::string line;
   std::getline(in, line);
   return line;
}

static FsClass worse(FsClass a, FsClass b)
{
   if (a == FS_REMOTE || b == FS_REMOTE) return FS_REMOTE;
   if (a == FS_UNPROVEN || b == FS_UNPROVEN) return FS_UNPROVEN;
   return FS_LOCAL;
}

static bool starts_with_digits(const std::string& s, size_t from)
{
   return from < s.size() && s[from] >= '0' && s[from] <= '9';
}

static FsClass block_device_class(const std::string& name, int depth)
{
   if (depth > 8 || name.empty())
      return FS_UNPROVEN;

   if (name.compare(0, 3, "nbd") == 0 && starts_with_digits(name, 3))
      return FS_REMOTE;
   if (name.compare(0, 3, "rbd") == 0 && starts_with_digits(name, 3))
      return FS_REMOTE;

   if ((name.compare(0, 3, "dm-") == 0 && starts_with_digits(name, 3)) ||
       (name.compare(0, 2, "md") == 0 && starts_with_digits(name, 2))) {
      std::string dir = sysfs_root() + "/block/" + name + "/slaves";
      DIR *d = opendir(dir.c_str());
      if (!d)
         return FS_UNPROVEN;
      FsClass result = FS_LOCAL;
      int count = 0;
      struct dirent *e;
      while ((e = readdir(d)) != nullptr) {
         if (e->d_name[0] == '.') continue;
         count++;
         result = worse(result, block_device_class(e->d_name, depth + 1));
      }
      closedir(d);
      return count ? result : FS_UNPROVEN;
   }

   if (name.compare(0, 4, "nvme") == 0 && starts_with_digits(name, 4)) {
      // nvme<ctrl>n<ns>[p<part>]: the controller is the leading "nvme<digits>".
      size_t end = 4;
      while (starts_with_digits(name, end)) end++;
      std::string transport = read_first_line(sysfs_root() + "/class/nvme/" + name.substr(0, end) + "/transport");
      if (transport.empty())
         return FS_UNPROVEN;
      return transport == "pcie" ? FS_LOCAL : FS_REMOTE;
   }

   return FS_LOCAL;   // a plain disk: the filesystem type decides
}

static void resolve_block_devices(std::vector<MountPoint>& mounts)
{
   std::map<std::string, std::string> devnums = read_mountinfo_devnums();
   for (auto& mp : mounts) {
      bool fuseblk = (mp.fstype == "fuseblk");
      if ((mp.cls != FS_LOCAL && !fuseblk) || mp.device.compare(0, 5, "/dev/") != 0)
         continue;
      if (!loop_name(mp.device).empty())
         continue;   // handled by resolve_loop_devices()

      // MAJ:MIN -> /sys/dev/block/MAJ:MIN, a symlink whose last component is the device name.
      std::string name;
      auto it = devnums.find(mp.path);
      if (it != devnums.end()) {
         char buf[PATH_MAX];
         ssize_t n = readlink((sysfs_root() + "/dev/block/" + it->second).c_str(), buf, sizeof(buf) - 1);
         if (n > 0) {
            std::string target(buf, n);
            size_t slash = target.rfind('/');
            name = (slash == std::string::npos) ? target : target.substr(slash + 1);
         }
      }
      if (name.empty()) {
         // Fall back to following the device node itself (/dev/mapper/x is a link to ../dm-N).
         char buf[PATH_MAX];
         if (realpath(mp.device.c_str(), buf)) {
            std::string r(buf);
            name = r.substr(r.rfind('/') + 1);
         }
      }
      if (name.empty())
         continue;   // cannot see the device: leave the filesystem type to decide (so fuseblk,
                     // which is Unproven by type, stays Unproven)

      FsClass c = block_device_class(name, 0);
      if (c != FS_LOCAL) {
         mp.cls = c;
         mp.backing = "device " + name;
      } else if (fuseblk) {
         mp.cls = FS_LOCAL;               // promoted: the device under it is local
         mp.avail_gb = get_available_gb(mp.path);
      }
   }
}

static void resolve_loop_devices(std::vector<MountPoint>& mounts)
{
   // Compute every result before storing any, so the order of the mounts cannot matter.
   std::vector<FsClass> result;
   std::vector<std::string> backing(mounts.size());
   for (size_t i = 0; i < mounts.size(); i++)
      result.push_back(effective_class(mounts[i], mounts, backing[i], 0));
   for (size_t i = 0; i < mounts.size(); i++) {
      if (loop_name(mounts[i].device).empty())
         continue;
      mounts[i].cls = result[i];
      mounts[i].backing = backing[i];
      if (result[i] == FS_LOCAL && mounts[i].avail_gb == 0)
         mounts[i].avail_gb = get_available_gb(mounts[i].path);
   }
}

// ---- Overlay layers --------------------------------------------------------------------------
// An overlay is as local as ALL of its layers (lowerdir, which may be a ':'-separated list,
// upperdir and workdir): one remote lower layer means reads go over the network.  Each layer is
// classified by the mount that covers it.  A layer that is covered by no mount, or only by "/"
// while the directory is not visible (the boot image of a diskless node, for example), cannot be
// classified, so the overlay is Unproven.  The ROOT overlay is handled by apply_root_overlay_rule()
// instead, because its lower layer is always hidden.
static std::string overlay_option(const std::string& options, const std::string& key)
{
   std::string needle = key + "=";
   size_t pos = 0;
   while ((pos = options.find(needle, pos)) != std::string::npos) {
      if (pos == 0 || options[pos-1] == ',') {
         size_t end = options.find(',', pos);
         return decode_mount_field(options.substr(pos + needle.size(),
                                                  end == std::string::npos ? std::string::npos
                                                                           : end - pos - needle.size()));
      }
      pos++;
   }
   return "";
}

static FsClass mount_class(const MountPoint& mp, const std::vector<MountPoint>& mounts, int depth,
                           std::string* deciding_layer = nullptr);

static FsClass layer_class(const std::string& dir, const MountPoint& overlay,
                           const std::vector<MountPoint>& mounts, int depth)
{
   const MountPoint *cover = find_mount_for_path(dir, mounts);
   if (!cover || cover == &overlay)
      return FS_UNPROVEN;
   if (cover->path == "/") {
      struct stat st;
      if (stat(dir.c_str(), &st) != 0)      // hidden: not visible from here
         return FS_UNPROVEN;
   }
   return mount_class(*cover, mounts, depth + 1);
}

// deciding_layer, if given, receives the layer that set the result: the first Remote layer if there
// is one, else the first Unproven one (empty if every layer is Local), so the reason can name it.
static FsClass mount_class(const MountPoint& mp, const std::vector<MountPoint>& mounts, int depth,
                           std::string* deciding_layer)
{
   if (mp.fstype != "overlay" || mp.cls == FS_LOCAL || mp.path == "/")
      return mp.cls;
   if (depth > 8)
      return FS_UNPROVEN;

   FsClass result = FS_LOCAL;
   int layers = 0;
   std::string lower = overlay_option(mp.options, "lowerdir");
   std::vector<std::string> dirs;
   size_t pos = 0;
   while (pos <= lower.size() && !lower.empty()) {
      size_t end = lower.find(':', pos);
      if (end == std::string::npos) end = lower.size();
      dirs.push_back(lower.substr(pos, end - pos));
      pos = end + 1;
   }
   dirs.push_back(overlay_option(mp.options, "upperdir"));
   dirs.push_back(overlay_option(mp.options, "workdir"));
   for (const auto& d : dirs) {
      if (d.empty()) continue;      // a read-only overlay has no upperdir/workdir
      layers++;
      FsClass c = layer_class(d, mp, mounts, depth);
      if (deciding_layer && ((c == FS_REMOTE && result != FS_REMOTE) ||
                             (c == FS_UNPROVEN && result == FS_LOCAL)))
         *deciding_layer = d;
      result = (c == FS_REMOTE || result == FS_REMOTE) ? FS_REMOTE
             : (c == FS_UNPROVEN || result == FS_UNPROVEN) ? FS_UNPROVEN : FS_LOCAL;
   }
   return layers ? result : FS_UNPROVEN;
}

static void resolve_overlays(std::vector<MountPoint>& mounts)
{
   std::vector<FsClass> result;
   std::vector<std::string> layer(mounts.size());
   for (size_t i = 0; i < mounts.size(); i++)
      result.push_back(mount_class(mounts[i], mounts, 0, &layer[i]));
   for (size_t i = 0; i < mounts.size(); i++) {
      if (mounts[i].fstype != "overlay" || mounts[i].path == "/" || mounts[i].cls == FS_LOCAL)
         continue;
      mounts[i].cls = result[i];
      mounts[i].backing = layer[i].empty() ? "" : "layer " + layer[i];
      if (result[i] == FS_LOCAL && mounts[i].avail_gb == 0)
         mounts[i].avail_gb = get_available_gb(mounts[i].path);
   }
}

static std::vector<MountPoint> parse_mounts()
{
   std::vector<MountPoint> mounts;
   // SPINDLE_CONFIG_HELPER_MOUNTS substitutes another file for /proc/mounts.  It exists so the
   // tests can describe remote mounts that the machine running them does not have; it is not
   // meant for users.
   const char *mounts_override = getenv("SPINDLE_CONFIG_HELPER_MOUNTS");
   std::ifstream mounts_file((mounts_override && *mounts_override) ? mounts_override : "/proc/mounts");
   std::string line;
   std::set<std::string> seen_paths;

   // When several mounts share a mount point, the kernel uses the LAST one listed (each is
   // mounted on top of the one before).  Walk the file backwards so that the first entry we meet
   // for a path is the one in effect; the "seen" test below then discards the shadowed ones.
   // (Before, the first entry won, so a path on an NFS mount stacked over a local one was
   // reported as local.)
   std::vector<std::string> lines;
   while (std::getline(mounts_file, line))
      lines.push_back(line);

   for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
      std::istringstream iss(*it);
      std::string device, path, fstype, options;

      if (!(iss >> device >> path >> fstype >> options)) {
         continue;
      }
      path = decode_mount_field(path);

      if (should_ignore_mount(path, fstype)) {
         continue;
      }

      // Skip duplicate paths
      if (seen_paths.count(path)) {
         continue;
      }
      seen_paths.insert(path);

      MountPoint mp(path, fstype);
      mp.options = options;
      mp.device = decode_mount_field(device);
      mp.cls = classify_filesystem(fstype);

      if (mp.cls == FS_LOCAL) {
         mp.avail_gb = get_available_gb(path);

         // Skip local mounts with < 1GB available: too small to hold Spindle's cache.  A side
         // effect: a path on such a mount is attributed to the mount that contains it, which may be
         // remote.  (statvfs() is called on the real path, so tests cannot fake a small mount.)
         if (mp.avail_gb < 1) {
            continue;
         }

         // Writability is deliberately NOT checked here.  The mount point itself is often
         // unwritable (/ is root-owned, /scratch is root-owned) while directories beneath it are
         // fine; dropping the mount made those directories look like they were on no known
         // filesystem.  analyze_path() and validate_tmpdir_path() check the target path itself.
      }

      mounts.push_back(mp);
   }

   // Sort by path length (longest first) for prefix matching
   std::sort(mounts.begin(), mounts.end(),
             [](const MountPoint& a, const MountPoint& b) {
                return a.path.length() > b.path.length();
             });

   // The passes depend on one another, so the order matters:
   //   1. block devices: an xfs on nbd must not count as Local for anything below;
   //   2. loop devices: a squashfs image takes the class of the file backing it;
   //   3. the root overlay rule, which needs the upper layer's mount fully resolved by 1 and 2
   //      (run earlier, an upper layer on an xfs-over-nbd was "Local by type" and was believed);
   //   4. loop devices again: a backing file that lives only on "/" is now judged by the root rule;
   //   5. overlays and loop devices once more, twice over: an overlay may sit on a loop image
   //      (needs the loop result) and a loop image may be backed by a file on an overlay (needs
   //      the overlay result).  Classes only ever move from Unproven to Local or Remote, so
   //      repeating converges; three rounds cover any chain a real system has.  A longer chain, or
   //      a cycle, simply stays Unproven.
   resolve_block_devices(mounts);
   resolve_loop_devices(mounts);
   apply_root_overlay_rule(mounts);
   resolve_loop_devices(mounts);
   for (int round = 0; round < 3; round++) {
      resolve_overlays(mounts);
      resolve_loop_devices(mounts);
   }

   return mounts;
}

enum ExpandResult {
   EXPAND_OK,
   EXPAND_UNDEFINED_VAR,
   EXPAND_EMPTY,
   EXPAND_ERROR
};

struct ExpandedPath {
   std::string expanded;
   ExpandResult result;
};

// Expand a path the way SPINDLE will, by calling Spindle's own parse_location_noerr()
// (src/utils/parseloc.c) instead of re-implementing its rules.
//
// Why not wordexp(), which this used to call: wordexp() applies SHELL rules, Spindle applies its
// own, and the two disagree.  Spindle expands only $NAME (letters and '_'; a digit ends the
// name), treats a backslash as an escape, gives $NUMBER (the session id) a meaning of its own,
// does not expand '~' or ${...}, and keeps spaces.  Found in review (Dec 2026): with NUMBER unset
// the helper dropped "$DIR/x.$NUMBER" ("Variable is not set") though Spindle accepts it; '~/x'
// was analyzed as the home directory though Spindle would use a literal '~'; and "a b" was
// analyzed as "a".  A helper that judges a different string than Spindle will use can bless or
// reject the wrong paths.  Spindle's own parser also handles commpaths, cachepaths and the
// prefix lists, so one call covers every option.
//
// parse_location_noerr() returns "" for an undefined variable, which cannot be told from an
// empty result.  So the variables are checked first, with the same tokenizing rule as
// parse_location() (see IS_ENVVAR_CHAR there), to report the cause.
//
// $NUMBER is expanded with a placeholder session number (0): the real one does not exist until
// Spindle runs, and only the directory the user named matters here (Spindle appends
// "/spindle.$NUMBER" itself).
static bool is_envvar_char(char c)
{
   return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static ExpandResult check_variables(const std::string& path)
{
   bool escaped = false;
   for (size_t i = 0; i < path.size(); i++) {
      char c = path[i];
      if (escaped) { escaped = false; continue; }
      if (c == '\\') { escaped = true; continue; }
      if (c != '$') continue;

      size_t j = i + 1;
      while (j < path.size() && is_envvar_char(path[j])) j++;
      std::string name = path.substr(i + 1, j - i - 1);
      if (name.empty())
         return EXPAND_ERROR;                  // a '$' with no name; Spindle fails on it too
      if (name != "NUMBER" && !getenv(name.c_str()))
         return EXPAND_UNDEFINED_VAR;
      i = j - 1;
   }
   return EXPAND_OK;
}

static ExpandedPath expand_path(const std::string& path)
{
   ExpandedPath ep;

   if (path.empty()) {
      ep.result = EXPAND_EMPTY;
      return ep;
   }

   ExpandResult vars = check_variables(path);
   if (vars != EXPAND_OK) {
      ep.result = vars;
      return ep;
   }

   std::vector<char> buf(path.begin(), path.end());
   buf.push_back('\0');
   char *expanded = parse_location_noerr(buf.data(), 0);
   if (!expanded) {
      ep.result = EXPAND_ERROR;                // e.g. too long
      return ep;
   }

   ep.expanded = expanded;
   free(expanded);
   ep.result = ep.expanded.empty() ? EXPAND_EMPTY : EXPAND_OK;
   return ep;
}

// Return the absolute, symlink-free form of path, even when the path does not exist yet.
//
// Why this is not just realpath(): realpath() fails for a path that does not exist, and
// commpaths/cachepaths are routinely directories Spindle has yet to create.  Returning the
// string unchanged in that case is wrong whenever a symlink sits in the existing part of the
// path.  Seen in review (Dec 2026): with $W/local/link -> a directory on NFS,
//     commpaths = $W/local/link          was rejected as REMOTE (it exists, so realpath worked)
//     commpaths = $W/local/link/newdir   was kept as local (realpath failed, the string was
//                                        looked up as written, and Spindle would then have created
//                                        its sockets on the NFS directory)
// So: resolve the longest prefix that does exist, then put the not-yet-existing remainder back.
// Anything that later asks "which filesystem is this on?" must be given the result of this
// function, never the path as written.
//
// The remainder is appended verbatim (including any "..", which cannot be resolved against a
// directory that does not exist).
static std::string resolve_real_path(const std::string& path)
{
   if (path.empty()) {
      return path;
   }

   std::string abs = path;
   if (path[0] != '/') {
      char cwd[PATH_MAX];
      if (!getcwd(cwd, sizeof(cwd))) {
         return path;   // cannot even make it absolute
      }
      abs = std::string(cwd) + "/" + path;
   }

   // Peel components off the end until the rest resolves.
   std::string remainder;
   std::string head = abs;
   while (true) {
      char resolved[PATH_MAX];
      if (realpath(head.c_str(), resolved) != nullptr) {
         std::string result(resolved);
         if (!remainder.empty()) {
            if (result.empty() || result.back() != '/')
               result += '/';
            result += remainder;
         }
         return result;
      }

      size_t slash = head.rfind('/');
      if (slash == std::string::npos || head == "/")
         return abs;    // nothing resolves (not even /); give back the absolute form

      std::string component = head.substr(slash + 1);
      if (!component.empty())
         remainder = remainder.empty() ? component : component + "/" + remainder;
      head = (slash == 0) ? "/" : head.substr(0, slash);
   }
}

static const MountPoint* find_mount_for_path(const std::string& resolved_path,
                                               const std::vector<MountPoint>& mounts)
{
   if (resolved_path.empty()) {
      return nullptr;
   }

   // Find longest matching mount point.  (parse_mounts() sorts longest-first.)
   //
   // The "/" mount needs care.  The test below is "is the path under mp.path + '/'", and for
   // mp.path == "/" that prefix is "//", which no path starts with, so the root filesystem used
   // to match nothing at all.  Any path without a mount of its own (e.g. /scratch/me on a node
   // whose root filesystem is local) then had no filesystem, which made determine_best_path()
   // fail ("No suitable local filesystem found") and made analyze_path() report an unknown
   // filesystem for a perfectly ordinary directory.  Building the prefix without doubling the
   // slash fixes that: "/" is the shortest mount, so it is only reached after every more
   // specific mount has failed to match, which is exactly the fallback we want.
   for (const auto& mp : mounts) {
      std::string prefix = mp.path;
      if (prefix.empty() || prefix.back() != '/')
         prefix += '/';
      if (resolved_path == mp.path || resolved_path.compare(0, prefix.size(), prefix) == 0) {
         return &mp;
      }
   }

   return nullptr;
}

// ---- Does a python path look like the user's own? ----------------------------------------------
// Heuristic (decided at the 2026-12-18 meeting): a python installation found by discovery is NOT
// suggested for python-prefix if a component of its path is the current user's name or the name of
// one of the user's groups.  Reasoning: a python the user built or installed themselves lives in a
// directory that carries their name (their home directory, /usr/workspace/<user>, /p/vast1/<user>,
// a project directory named for the group), and its files can be written or replaced while a job
// runs, so caching them is unsafe.  A system python (/usr/bin, /collab/usr/gapps/...) normally
// carries neither.  The rule is deliberately cheap and may be wrong in both directions: it does not
// look at permissions, and it needs no list of site-specific directories (that knowledge is
// site-specific; scanning the tree for writable directories was tried and removed, it is slow on
// big installations).
//
// Whole path components only, compared case-sensitively: a user named "bin" is unlucky, but
// "/usr/bin/python3" must not be excluded for anyone else.
//
// Names come from the same sources as whoami and groups: the effective uid through getpwuid(), and
// the effective gid plus the supplementary groups through getgroups() and getgrgid() (not $USER,
// which is only a convention and is wrong after su or sudo).  A group id with no name (the sandbox
// maps its extra groups to 65534, which has none) is skipped.
// SPINDLE_CONFIG_HELPER_NAMES, a ':'-separated list, replaces the lookup; it exists only so tests
// do not depend on who runs them (a scratch directory under the user's own home would otherwise
// match, and a container may run as root).
static std::set<std::string> current_user_names()
{
   std::set<std::string> names;

   const char *override = getenv("SPINDLE_CONFIG_HELPER_NAMES");
   if (override) {
      size_t pos = 0;
      std::string all(override);
      while (pos <= all.size()) {
         size_t end = all.find(':', pos);
         if (end == std::string::npos) end = all.size();
         if (end > pos) names.insert(all.substr(pos, end - pos));
         pos = end + 1;
      }
      return names;
   }

   struct passwd *pw = getpwuid(geteuid());
   if (pw && pw->pw_name && *pw->pw_name)
      names.insert(pw->pw_name);

   std::vector<gid_t> gids;
   gids.push_back(getegid());
   int n = getgroups(0, nullptr);
   if (n > 0) {
      std::vector<gid_t> list(n);
      n = getgroups(n, list.data());
      for (int i = 0; i < n; i++)
         gids.push_back(list[i]);
   }
   for (gid_t g : gids) {
      struct group *gr = getgrgid(g);
      if (gr && gr->gr_name && *gr->gr_name)
         names.insert(gr->gr_name);
   }
   return names;
}

// The user or group name that is a whole component of path, or "" if there is none.
static std::string user_name_in_path(const std::string& path, const std::set<std::string>& names)
{
   size_t pos = 0;
   while (pos < path.size()) {
      size_t end = path.find('/', pos);
      if (end == std::string::npos) end = path.size();
      std::string component = path.substr(pos, end - pos);
      if (!component.empty() && names.count(component))
         return component;
      pos = end + 1;
   }
   return "";
}

struct PathAnalysis {
   std::string original;
   std::string expanded;
   std::string resolved;
   bool is_ok;
   std::vector<std::string> warnings;
   const MountPoint* mount;

   PathAnalysis(const std::string& orig) : original(orig), is_ok(false), mount(nullptr) {}
};

// Reasons a python-prefix entry is probably not worth suggesting (empty if none).  Two cheap
// heuristics, decided at the 2026-12-18 meeting; both may be wrong, which is acceptable for this tool:
//   * the path carries the user's or a group's name: probably the user's own installation, whose
//     files can change while a job runs (see current_user_names());
//   * Spindle caches to avoid hitting a REMOTE filesystem, so a python that is not on one gains
//     nothing: Local ("no need to cache") or Unproven (not shown to be remote, so it may not need
//     caching).  A path under no known mount counts as Unproven.
// The caller decides what to do: a discovered or default entry is left out; an entry the user
// wrote is kept, with a WARNING repeating these reasons, so that a spindle.conf sent in with a bug
// report shows what the helper saw.  The texts are written to follow "Kept X, but " and
// "Skipped X from Python discovery: ".
static std::vector<std::string> python_doubts(const PathAnalysis& a, const std::set<std::string>& names)
{
   std::vector<std::string> doubts;

   std::string who = user_name_in_path(a.resolved, names);
   if (who.empty())
      who = user_name_in_path(a.expanded, names);
   if (!who.empty())
      doubts.push_back("the path contains \"" + who + "\" (your user or group name), so this is "
                       "probably your own Python installation, whose files can change while a job runs");

   const MountPoint *m = a.mount;
   if (m && m->cls == FS_LOCAL)
      doubts.push_back("it is on a node-local filesystem (" + m->fstype + ")" + backing_phrase(*m) +
                       ", no need to cache");
   else if (m && m->cls == FS_UNPROVEN)
      doubts.push_back("it is not shown to be on a remote filesystem (" + m->fstype + ")" +
                       backing_phrase(*m) + ", so it may not need caching");
   else if (!m)
      doubts.push_back("its filesystem is unknown, so it is not shown to be remote and may not need caching");

   return doubts;
}

// Despite the name, this returns the nearest EXISTING ancestor of path (path itself if it exists),
// not a writable one; the caller tests that directory with access(W_OK).  A missing commpath is
// judged by this directory because Spindle will create the rest.
static std::string find_writable_parent(const std::string& path)
{
   std::string test_path = path;

   while (!test_path.empty() && test_path != "/") {
      if (access(test_path.c_str(), F_OK) == 0) {
         return test_path;     // exists; the caller checks whether it is writable
      }

      // Move to parent
      size_t last_slash = test_path.rfind('/');
      if (last_slash == std::string::npos) {
         break;
      }
      test_path = test_path.substr(0, last_slash);
      if (test_path.empty()) {
         test_path = "/";
      }
   }

   return "/";
}

// Examine one path from a configuration list and say what is wrong with it, if anything.
//
// The result carries its problems as warning STRINGS, and output_path_option() decides what to do
// by comparing those strings literally (e.g. warning == "Path exists but is not writable").  So
// the wording here is a contract: change a message and the matching test in output_path_option()
// must change with it, or the problem silently stops being treated as critical.
//
// check_for_python selects python-prefix rules (the path is only read, so no writability or
// filesystem checks; it must exist, and an installation prefix must contain bin/python*).
// Otherwise the commpath/cachepath rules apply.  is_ok means "no warnings at all"; a path can
// be usable with warnings (e.g. it does not exist yet but its parent is writable).
static PathAnalysis analyze_path(const std::string& path, const std::vector<MountPoint>& mounts,
                                   bool check_for_python = false)
{
   PathAnalysis analysis(path);

   if (path.empty()) {
      analysis.warnings.push_back("Path is empty");
      return analysis;
   }

   // Expand variables
   ExpandedPath ep = expand_path(path);
   analysis.expanded = ep.expanded;

   if (ep.result == EXPAND_UNDEFINED_VAR) {
      analysis.warnings.push_back("Variable is not set");
      return analysis;
   } else if (ep.result == EXPAND_EMPTY) {
      analysis.warnings.push_back("Variable expands to empty string");
      return analysis;
   } else if (ep.result == EXPAND_ERROR) {
      analysis.warnings.push_back("Cannot expand path");
      return analysis;
   }

   // Spindle does not expand '~' (see expand_path()), so "~/x" would be a directory literally
   // named "~" relative to wherever Spindle runs, which does not exist: Spindle's realize()
   // (src/utils/parseloc.c) needs the first component of a relative path to exist already.
   // Leave such a path out and say why, instead of analyzing the home directory it resembles.
   if (path[0] == '~') {
      analysis.warnings.push_back("Path begins with '~', which Spindle does not expand");
      return analysis;
   }

   // A relative path is resolved against the directory Spindle happens to be started in, which
   // the helper cannot know, and Spindle rejects one whose first component does not exist there
   // (realize(), as above; this includes a literal "" left by commpaths = ""). Require absolute.
   if (analysis.expanded[0] != '/') {
      analysis.warnings.push_back("Path is not absolute");
      return analysis;
   }

   // Check for empty segments (e.g., /var// from /var/$EMPTY/)
   if (analysis.expanded.find("//") != std::string::npos) {
      analysis.warnings.push_back("Path contains empty segment (variable may be empty)");
   }

   // Resolve to real path
   analysis.resolved = resolve_real_path(ep.expanded);

   // Check for kernel filesystems first (these are always OK)
   if (is_kernel_filesystem(analysis.resolved)) {
      analysis.is_ok = true;
      return analysis;
   }

   // Check if path exists
   bool path_exists = false;
   struct stat st;
   if (stat(analysis.resolved.c_str(), &st) == 0) {
      path_exists = true;
   } else {
      // For non-python paths, check if parent is writable
      if (!check_for_python) {
         std::string parent = find_writable_parent(analysis.resolved);
         bool parent_writable = (access(parent.c_str(), W_OK) == 0);

         if (parent_writable) {
            analysis.warnings.push_back("Path does not exist (will be created by Spindle)");
         } else {
            analysis.warnings.push_back("Path does not exist and parent directory is not writable");
            analysis.is_ok = false;
            return analysis;
         }
      } else {
         // Python prefix must exist
         analysis.warnings.push_back("Path does not exist");
         return analysis;
      }
   }

   // Special validation for Python prefix
   if (check_for_python && path_exists) {
      // Check for bin/python or bin/python3
      std::string python_path = analysis.resolved + "/bin/python";
      std::string python3_path = analysis.resolved + "/bin/python3";

      bool has_python = (access(python_path.c_str(), X_OK) == 0);
      bool has_python3 = (access(python3_path.c_str(), X_OK) == 0);

      if (!has_python && !has_python3) {
         analysis.warnings.push_back("No bin/python or bin/python3 found (not a Python installation?)");
      }
   }

   // An existing commpath/cachepath that we cannot write to is unusable: Spindle has to create
   // sockets and cache files there.  (A missing path is judged by its parent, above.)  Python
   // prefixes are only read, so this does not apply to them.
   if (!check_for_python && path_exists && access(analysis.resolved.c_str(), W_OK) != 0) {
      analysis.warnings.push_back("Path exists but is not writable");
      return analysis;
   }

   // Spindle creates spindle.<id> inside the entry (or, if the entry does not exist yet, creates
   // the missing directories, which inherit the setgid bit from the nearest existing ancestor)
   // and then insists on mode exactly 0700 (src/utils/spindle_mkdir.c, check_directory()).  A
   // setgid directory therefore makes Spindle fail, silently, with exit status 255.  This is a
   // Spindle bug, so the path is kept and the warning is emitted by output_path_option().
   // The string is matched literally there.
   if (!check_for_python) {
      struct stat gst;
      std::string creator = path_exists ? analysis.resolved : find_writable_parent(analysis.resolved);
      if (stat(creator.c_str(), &gst) == 0 && S_ISDIR(gst.st_mode) && (gst.st_mode & S_ISGID))
         analysis.warnings.push_back("Directory has the setgid bit set");
   }

   // python-prefix entries only need the mount to be looked up: output_path_option() applies the
   // python rules (python_doubts()), so no warning is added here.
   if (check_for_python)
      analysis.mount = find_mount_for_path(analysis.resolved, mounts);

   // Find mount point (only for cache/comm paths, not python prefix)
   if (!check_for_python) {
      analysis.mount = find_mount_for_path(analysis.resolved, mounts);

      if (!analysis.mount) {
         analysis.warnings.push_back("Cannot determine filesystem type");
         return analysis;
      }

      if (analysis.mount->cls == FS_REMOTE) {
         analysis.warnings.push_back("Path is on REMOTE filesystem (" + analysis.mount->fstype + ")" +
                                     (analysis.mount->backing.empty() ? "" :
                                      backing_phrase(*analysis.mount)));
         return analysis;
      }

      if (analysis.mount->cls == FS_UNPROVEN) {
         analysis.warnings.push_back("Cannot show the filesystem is node-local (" + analysis.mount->fstype + ")" +
                                     (analysis.mount->backing.empty() ? "" :
                                      backing_phrase(*analysis.mount)));
         return analysis;
      }
   }

   // All checks passed (or acceptable warnings)
   if (analysis.warnings.empty()) {
      analysis.is_ok = true;
   }

   return analysis;
}

static std::string get_timestamp()
{
   time_t now = time(nullptr);
   char buf[80];
   strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", localtime(&now));
   return std::string(buf);
}

static bool test_directory_writable(const std::string& path)
{
   // Try to create a test file in the directory
   std::string testfile = path + "/.spindle_config_test_" + std::to_string(getpid());

   int fd = open(testfile.c_str(), O_CREAT | O_WRONLY | O_EXCL, 0600);
   if (fd < 0) {
      return false;
   }

   close(fd);
   unlink(testfile.c_str());
   return true;
}

static bool validate_tmpdir_path(const std::string& path,
                                  const std::vector<MountPoint>& mounts,
                                  std::string& error_msg)
{
   // Resolve the path (in case it's a symlink)
   std::string resolved = resolve_real_path(path);

   // Check if path exists
   struct stat st;
   if (stat(resolved.c_str(), &st) != 0) {
      error_msg = "Path does not exist: " + path;
      if (resolved != path) {
         error_msg += " (resolves to " + resolved + ")";
      }
      return false;
   }

   // Check if it's a directory
   if (!S_ISDIR(st.st_mode)) {
      error_msg = "Not a directory: " + path;
      return false;
   }

   // Check if writable
   if (!test_directory_writable(resolved)) {
      error_msg = "Directory is not writable: " + path;
      return false;
   }

   // Check if on local filesystem
   const MountPoint* mp = find_mount_for_path(resolved, mounts);
   if (!mp) {
      error_msg = "Cannot determine filesystem type for: " + path;
      return false;
   }

   if (mp->cls == FS_REMOTE) {
      error_msg = "Path is on REMOTE filesystem (" + mp->fstype + "): " + path;
      return false;
   }
   if (mp->cls == FS_UNPROVEN) {
      error_msg = "Cannot show the filesystem is node-local (" + mp->fstype + "): " + path;
      return false;
   }

   return true;
}

static std::string determine_best_path(const std::vector<MountPoint>& mounts,
                                        std::vector<std::string>& warnings)
{
   // Priority order: TMPDIR, TEMPDIR, TMP, then /tmp
   const char* env_vars[] = {"TMPDIR", "TEMPDIR", "TMP", nullptr};
   bool any_env_set = false;
   std::string first_valid_path;
   std::string first_valid_var;      // which environment variable first_valid_path came from

   // Check environment variables
   for (int i = 0; env_vars[i] != nullptr; i++) {
      const char* env_value = getenv(env_vars[i]);

      if (env_value && env_value[0] != '\0') {
         any_env_set = true;
         std::string tmpdir = env_value;
         std::string error_msg;

         if (validate_tmpdir_path(tmpdir, mounts, error_msg)) {
            if (first_valid_path.empty()) {
               first_valid_path = tmpdir;
               first_valid_var = env_vars[i];
            }
         }
      }
   }

   // Generate appropriate WARNING or Note for TMPDIR section
   if (!any_env_set) {
      warnings.push_back("WARNING:  The TMPDIR environment variable was not set.");
   } else if (!first_valid_path.empty()) {
      if (first_valid_var == "TMPDIR")
         warnings.push_back("Note:  The TMPDIR path is local and writeable.");
      else
         // TMPDIR itself was unset or unusable; say which variable supplied the path.
         warnings.push_back("Note:  TMPDIR is not set to a usable path; using " + first_valid_var +
                            " (" + first_valid_path + "), which is local and writeable.");
   } else {
      warnings.push_back("WARNING:  The TMPDIR environment variable is not a local, writeable filesystem.");
   }

   // Return best path found, or fall back to /tmp
   if (!first_valid_path.empty()) {
      return first_valid_path;
   }

   // Fall back to /tmp
   std::string error_msg;
   if (validate_tmpdir_path("/tmp", mounts, error_msg)) {
      return "/tmp";
   }

   // No suitable path found
   return "";
}

// Quote a string as ONE word for /bin/sh, for commands built as strings and run with popen().
// Wrapped in single quotes, with each embedded ' written as '\'' (close, escaped quote, reopen).
// Used for the python interpreter path (a PYTHONHOME or PATH directory containing a space used
// to split the command in two) and for the ssh host name.
static std::string shell_quote(const std::string& s)
{
   std::string out = "'";
   for (char c : s) {
      if (c == '\'')
         out += "'\\''";
      else
         out += c;
   }
   out += "'";
   return out;
}

// Helper: Try to run a python binary and get its sys.prefix and sys.path
// Returns true if successful, populating paths.
//
// If prefix_out is non-null, it receives sys.prefix (the first line printed).  The caller
// needs it because the two kinds of entry are validated differently; see the comment on
// PythonDiscoveryResult::module_paths.
//
// Only directories are accepted.  Spindle uses each python-prefix entry as a path prefix that
// selects files to cache, so a regular file (a .zip or .egg on PYTHONPATH, say) is meaningless
// there.  Entries that exist but are not directories are reported through skipped_out, if given,
// so the caller can say so instead of dropping them silently.
static bool query_python_paths(const std::string& python_cmd, std::set<std::string>& paths,
                               std::string* prefix_out = nullptr,
                               std::vector<std::string>* skipped_out = nullptr)
{
   // python_cmd is quoted: it comes from PYTHONHOME or PATH, and a space in it would otherwise
   // split the command ("$W/py home/bin/python3" ran "$W/py" with an argument).
   std::string cmd = shell_quote(python_cmd) + " -c \"import sys; print(sys.prefix); print('\\n'.join(sys.path))\" 2>/dev/null";
   FILE* fp = popen(cmd.c_str(), "r");
   if (!fp) {
      return false;
   }

   bool found_any = false;
   bool first_line = true;
   char line[PATH_MAX];
   while (fgets(line, sizeof(line), fp) != nullptr) {
      // Remove trailing newline
      size_t len = strlen(line);
      if (len > 0 && line[len-1] == '\n') {
         line[len-1] = '\0';
      }

      // The script prints sys.prefix first, then one sys.path entry per line.
      bool is_prefix_line = first_line;
      first_line = false;

      if (strlen(line) > 0) {
         // Check if this looks like a valid path
         if (line[0] == '/' && access(line, F_OK) == 0) {
            struct stat st;
            if (stat(line, &st) != 0 || !S_ISDIR(st.st_mode)) {
               if (skipped_out)
                  skipped_out->push_back(line);
               continue;
            }
            paths.insert(line);
            found_any = true;
            if (is_prefix_line && prefix_out)
               *prefix_out = line;
         }
      }
   }

   int status = pclose(fp);
   int exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;

   return (exit_code == 0 && found_any);
}

// Result structure for python discovery
struct PythonDiscoveryResult {
   std::vector<std::string> paths;
   std::vector<std::string> warnings;
   std::vector<std::string> notes;

   // Why this exists (bug seen on a NERSC system, Dec 2026):
   //
   // Discovery collects two different kinds of directory:
   //   * installation prefixes: sys.prefix of each python we ran, e.g. /usr.  These have
   //     bin/python or bin/python3, and it is meaningful to ask "is this a Python install?".
   //   * module directories: the other sys.path entries, e.g. /opt/nersc/pymon or a
   //     site-packages directory.  These hold importable code and normally have NO bin/.
   //
   // Spindle uses every python-prefix entry at runtime as a path prefix that selects files
   // to cache (src/client/client/client.c, parse_python_prefixes), so a module directory is
   // a perfectly good entry.  Originally every entry had to contain bin/python*, which
   // silently dropped each module directory while still printing "Added <dir> from Python
   // discovery", leaving the output self-contradictory (python-prefix = /usr only).
   //
   // So we remember which paths are module directories and exempt them from the bin/python*
   // test.  They still must exist (query_python_paths already checks that).
   std::set<std::string> module_paths;

   // sys.path entries that exist but are not directories (zip/egg files).  Not usable as a
   // prefix; reported to the user as notes rather than dropped silently.
   std::vector<std::string> non_directories;
};

// Discover Python installations from system python and PYTHONHOME
static PythonDiscoveryResult discover_python_paths()
{
   PythonDiscoveryResult result;
   std::set<std::string> all_paths;

   // Step 1: Save PYTHONHOME if set
   const char* pythonhome_env = getenv("PYTHONHOME");
   std::string saved_pythonhome;
   bool had_pythonhome = (pythonhome_env != nullptr);
   if (had_pythonhome) {
      saved_pythonhome = pythonhome_env;
   }

   // Step 2-3: Unset PYTHONHOME to get clean system python
   if (had_pythonhome) {
      unsetenv("PYTHONHOME");
   }

   std::string system_python;
   bool found_system_python = false;
   std::set<std::string> install_prefixes;  // every sys.prefix we saw, from any python

   // Try python3 first, then python
   FILE* fp = popen("which python3 2>/dev/null", "r");
   if (fp) {
      char path[PATH_MAX];
      if (fgets(path, sizeof(path), fp) != nullptr) {
         size_t len = strlen(path);
         if (len > 0 && path[len-1] == '\n') path[len-1] = '\0';
         if (strlen(path) > 0 && access(path, X_OK) == 0) {
            system_python = path;
            found_system_python = true;
         }
      }
      pclose(fp);
   }

   if (!found_system_python) {
      fp = popen("which python 2>/dev/null", "r");
      if (fp) {
         char path[PATH_MAX];
         if (fgets(path, sizeof(path), fp) != nullptr) {
            size_t len = strlen(path);
            if (len > 0 && path[len-1] == '\n') path[len-1] = '\0';
            if (strlen(path) > 0 && access(path, X_OK) == 0) {
               system_python = path;
               found_system_python = true;
            }
         }
         pclose(fp);
      }
   }

   // Query system python if found
   if (found_system_python) {
      std::set<std::string> system_paths;
      std::string system_prefix;
      if (query_python_paths(system_python, system_paths, &system_prefix, &result.non_directories)) {
         result.notes.push_back("Found system Python at " + system_python);
         if (!system_prefix.empty())
            install_prefixes.insert(system_prefix);
         for (const auto& path : system_paths) {
            all_paths.insert(path);
            if (path != system_prefix)
               result.module_paths.insert(path);
         }
      }
   }

   // Step 4: Restore PYTHONHOME
   if (had_pythonhome) {
      setenv("PYTHONHOME", saved_pythonhome.c_str(), 1);
   }

   // Step 5-7: Check PYTHONHOME python if it was set
   if (had_pythonhome) {
      std::string pythonhome_python;
      bool found_pythonhome_python = false;

      // Look for $PYTHONHOME/bin/python3 or $PYTHONHOME/bin/python
      std::string py3_path = saved_pythonhome + "/bin/python3";
      std::string py_path = saved_pythonhome + "/bin/python";

      if (access(py3_path.c_str(), X_OK) == 0) {
         pythonhome_python = py3_path;
         found_pythonhome_python = true;
      } else if (access(py_path.c_str(), X_OK) == 0) {
         pythonhome_python = py_path;
         found_pythonhome_python = true;
      }

      if (found_pythonhome_python) {
         // Try to run it and get paths
         std::set<std::string> pythonhome_paths;
         std::string pythonhome_prefix;
         if (query_python_paths(pythonhome_python, pythonhome_paths, &pythonhome_prefix, &result.non_directories)) {
            // Success! Add PYTHONHOME paths first (they take priority)
            if (!pythonhome_prefix.empty())
               install_prefixes.insert(pythonhome_prefix);
            for (const auto& path : pythonhome_paths) {
               all_paths.insert(path);
               if (path != pythonhome_prefix)
                  result.module_paths.insert(path);
            }
            result.notes.push_back("Found PYTHONHOME Python at " + pythonhome_python);
         } else {
            result.warnings.push_back("PYTHONHOME is set to '" + saved_pythonhome +
                                     "' but running " + pythonhome_python + " failed");
         }
      } else {
         result.warnings.push_back("PYTHONHOME is set to '" + saved_pythonhome +
                                  "' but no python binary found there");
      }
   } else {
      result.notes.push_back("PYTHONHOME not set, using system Python");
   }

   // Step 11: Check if we found any python at all
   if (!found_system_python && !had_pythonhome) {
      result.warnings.push_back("No Python installation found");
   } else if (!found_system_python && had_pythonhome) {
      // Already warned about PYTHONHOME issues above
   }

   // A directory that is sys.prefix for one python but merely a sys.path entry for another
   // (e.g. $PYTHONHOME showing up in the system python's sys.path) is an installation, so it
   // must still be held to the bin/python* test.
   for (const auto& prefix : install_prefixes)
      result.module_paths.erase(prefix);

   result.paths = std::vector<std::string>(all_paths.begin(), all_paths.end());
   return result;
}

// Deduplicate paths by keeping only top-level directories
// If /foo is in the list and /foo/bar is also in the list, keep only /foo
static std::vector<std::string> deduplicate_paths(const std::vector<std::string>& paths)
{
   if (paths.empty()) return paths;

   // Sort by path length (shortest first)
   std::vector<std::string> sorted_paths = paths;
   std::sort(sorted_paths.begin(), sorted_paths.end(),
             [](const std::string& a, const std::string& b) {
                return a.length() < b.length();
             });

   std::vector<std::string> result;
   for (const auto& path : sorted_paths) {
      bool is_subpath = false;

      // Check if this path is under any already-kept path
      for (const auto& kept : result) {
         // Check if path starts with kept/
         if (path.size() > kept.size() &&
             path.compare(0, kept.size(), kept) == 0 &&
             (path[kept.size()] == '/' || kept == "/")) {
            is_subpath = true;
            break;
         }
      }

      if (!is_subpath) {
         result.push_back(path);
      }
   }

   return result;
}

// Returns the first remote mount that affects prefix, or nullptr if there is none.  Two cases:
//   - prefix is itself on a remote filesystem (the mount covering it is remote).  This is the
//     NFS-root case: a remote mount at "/" is neither at nor under "/var", so looking only
//     downward would call /var node-local.
//   - a remote filesystem is mounted at or below prefix.
// Bind mounts are not considered (/proc/mounts does not distinguish them).
static const MountPoint* find_remote_mount_under(const std::string& prefix, const std::vector<MountPoint>& mounts)
{
   const MountPoint* covering = find_mount_for_path(prefix, mounts);
   if (covering && !covering->is_local()) {
      return covering;
   }

   std::string prefix_slash = prefix;
   if (prefix != "/" && prefix_slash.back() != '/') {
      prefix_slash += "/";
   }

   for (const auto& mp : mounts) {
      if (mp.is_local()) continue;

      // Check if this non-local mount is under prefix
      if (mp.path == prefix || mp.path.find(prefix_slash) == 0) {
         return &mp;
      }
   }
   return nullptr;
}

static bool has_remote_mount_under(const std::string& prefix, const std::vector<MountPoint>& mounts)
{
   return find_remote_mount_under(prefix, mounts) != nullptr;
}

// Split a colon-separated path list into a set, dropping empty entries and one trailing '/'
// from each so that "/var/" and "/var" compare equal.
static std::set<std::string> split_path_list(const std::string& list)
{
   std::set<std::string> result;
   size_t pos = 0;
   while (pos < list.length()) {
      size_t end = list.find(':', pos);
      if (end == std::string::npos) end = list.length();
      std::string path = list.substr(pos, end - pos);
      if (!path.empty() && path.back() == '/') path.pop_back();
      if (!path.empty()) result.insert(path);
      pos = end + 1;
   }
   return result;
}

// Build the list of top-level directories that are node-local.
//
// Each directory is judged by where it REALLY lives.  On many systems /bin, /lib and /lib64 are
// symlinks into /usr; if /usr is remote, those names are remote too even though nothing is
// mounted at or under "/bin" itself.  So the lookup uses the resolved path, while the list
// keeps the name as it appears under "/" (that is what Spindle matches file names against).
//
// SPINDLE_CONFIG_HELPER_ROOT substitutes another directory for "/" when listing top-level
// names.  Like SPINDLE_CONFIG_HELPER_MOUNTS it exists only so tests can build a root with
// symlinks in it; it is not meant for users.
static std::vector<std::string> generate_localprefix(const std::vector<MountPoint>& mounts)
{
   std::vector<std::string> local_dirs;

   // Always include kernel filesystems
   local_dirs.push_back("/proc");
   local_dirs.push_back("/sys");
   local_dirs.push_back("/dev");

   const char *root_override = getenv("SPINDLE_CONFIG_HELPER_ROOT");
   std::string rootdir = (root_override && *root_override) ? root_override : "/";
   if (rootdir.back() != '/')
      rootdir += '/';

   // Get top-level directories
   DIR* dir = opendir(rootdir.c_str());
   if (!dir) {
      return local_dirs;
   }

   struct dirent* entry;
   while ((entry = readdir(dir)) != nullptr) {
      if (entry->d_name[0] == '.') continue;

      std::string top_level = std::string("/") + entry->d_name;

      // Skip if already added (kernel filesystems)
      if (top_level == "/proc" || top_level == "/sys" || top_level == "/dev") {
         continue;
      }

      // Where the entry really is (it may be a symlink).
      std::string real = resolve_real_path(rootdir + entry->d_name);

      // Check if directory (stat follows symlinks; a dangling link is skipped)
      struct stat st;
      if (stat(real.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
         continue;
      }

      // Skip if it is on a remote filesystem, or has one mounted underneath
      if (has_remote_mount_under(real, mounts)) {
         continue;
      }

      local_dirs.push_back(top_level);
   }
   closedir(dir);

   // Sort for consistent output (kernel filesystems first)
   std::sort(local_dirs.begin() + 3, local_dirs.end());

   return local_dirs;
}

static std::string get_hostname_for_ssh()
{
   char hostname[256];
   if (gethostname(hostname, sizeof(hostname)) != 0) {
      return "";
   }
   return std::string(hostname);
}

// Forward declaration
static bool test_ssh_connectivity(const std::string& hostname, std::string& error_msg);

// Structure to hold SSH test results for MPI communication
struct SSHTestResult {
   int rank;
   int target_rank;
   bool success;
   char error_msg[256];
   char source_host[256];
   char target_host[256];
};

// Ring topology SSH test: each rank tests SSH to next rank
static void test_ssh_ring(int mpi_rank, int mpi_size, std::vector<std::string>& warnings)
{
   // Get local hostname
   std::string local_hostname = get_hostname_for_ssh();

   // Exchange hostnames among all ranks using MPI_Allgather
   // These arrays grow with the number of ranks, so they live on the heap: as stack arrays
   // (all_hosts is 256 bytes per rank, all_results about 800) they would pass an 8 MB stack limit
   // at several thousand ranks.
   const int MAX_HOSTNAME_LEN = 256;
   char local_host[MAX_HOSTNAME_LEN];
   std::vector<char> all_hosts((size_t)MAX_HOSTNAME_LEN * mpi_size);

   strncpy(local_host, local_hostname.c_str(), MAX_HOSTNAME_LEN - 1);
   local_host[MAX_HOSTNAME_LEN - 1] = '\0';

   MPI_Allgather(local_host, MAX_HOSTNAME_LEN, MPI_CHAR,
                 all_hosts.data(), MAX_HOSTNAME_LEN, MPI_CHAR,
                 MPI_COMM_WORLD);

   // Determine target: (rank + 1) % size
   int target_rank = (mpi_rank + 1) % mpi_size;
   std::string target_hostname(&all_hosts[(size_t)target_rank * MAX_HOSTNAME_LEN]);

   // Test SSH to target
   SSHTestResult result;
   result.rank = mpi_rank;
   result.target_rank = target_rank;
   strncpy(result.source_host, local_hostname.c_str(), 255);
   result.source_host[255] = '\0';
   strncpy(result.target_host, target_hostname.c_str(), 255);
   result.target_host[255] = '\0';

   std::string ssh_error;
   result.success = test_ssh_connectivity(target_hostname, ssh_error);
   strncpy(result.error_msg, ssh_error.c_str(), 255);
   result.error_msg[255] = '\0';

   // Gather all results to rank 0
   // Only rank 0 receives anything, so only rank 0 needs the space (the receive buffer is
   // ignored on the other ranks).
   std::vector<SSHTestResult> all_results(mpi_rank == 0 ? (size_t)mpi_size : 0);
   MPI_Gather(&result, sizeof(SSHTestResult), MPI_BYTE,
              all_results.data(), sizeof(SSHTestResult), MPI_BYTE,
              0, MPI_COMM_WORLD);

   // Rank 0 processes and reports results
   if (mpi_rank == 0) {
      int successful_tests = 0;
      bool all_passed = true;

      for (int i = 0; i < mpi_size; i++) {
         if (all_results[i].success) {
            successful_tests++;
         } else {
            all_passed = false;
         }
      }

      // Count unique nodes from the hostname list
      std::set<std::string> unique_nodes;
      for (int i = 0; i < mpi_size; i++) {
         std::string hostname(&all_hosts[(size_t)i * MAX_HOSTNAME_LEN]);
         if (!hostname.empty()) {
            unique_nodes.insert(hostname);
         }
      }
      int num_nodes = unique_nodes.size();

      if (all_passed) {
         char msg[512];
         snprintf(msg, sizeof(msg), "Note:  Tested ssh successfully under MPI using %d ranks across %d nodes.",
                  mpi_size, num_nodes);
         warnings.push_back(std::string(msg));
      } else {
         warnings.push_back("WARNING:  Executing under MPI, but ssh communication among compute nodes failed.");

         // Report detailed failures as additional lines
         char msg[512];
         for (int i = 0; i < mpi_size; i++) {
            if (!all_results[i].success) {
               snprintf(msg, sizeof(msg), "#   Rank %d (%s) -> Rank %d (%s): FAILED - %s",
                       all_results[i].rank, all_results[i].source_host,
                       all_results[i].target_rank, all_results[i].target_host,
                       all_results[i].error_msg);
               warnings.push_back(std::string(msg));
            }
         }
      }
   }
}

static bool test_ssh_connectivity(const std::string& hostname, std::string& error_msg)
{
   if (hostname.empty()) {
      error_msg = "Could not determine hostname";
      return false;
   }

   // Build SSH command: ssh -o BatchMode=yes -o ConnectTimeout=10 -- '<hostname>' /bin/true
   //
   // The hostname was reported by another rank and is handed to a shell by popen(), so it is
   // single-quoted (an embedded ' is written '\'' ) and follows "--" so that a name beginning
   // with '-' cannot be taken for an ssh option.  Real hostnames never need this; it only
   // means a corrupt or hostile name cannot run a command.
   std::string quoted = shell_quote(hostname);
   //
   // StrictHostKeyChecking=no keeps an unknown host from failing the test just because nobody has
   // accepted its key yet (BatchMode cannot ask).  Left alone, that option also ADDS the key to
   // the user's ~/.ssh/known_hosts, a side effect no diagnostic should have, so keys are sent to
   // /dev/null instead.  ssh then announces "Permanently added ... to the list of known hosts" on
   // every run, and that text would be mistaken for the failure reason below (we show the first
   // 100 characters of ssh's output when we do not recognize the error), so LogLevel=ERROR
   // silences it.
   std::string cmd = "ssh -o BatchMode=yes -o ConnectTimeout=10 -o StrictHostKeyChecking=no "
                     "-o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -- " + quoted + " /bin/true 2>&1";

   FILE* fp = popen(cmd.c_str(), "r");
   if (!fp) {
      error_msg = "Failed to execute ssh command";
      return false;
   }

   // Read any error output
   char buffer[256];
   std::string output;
   while (fgets(buffer, sizeof(buffer), fp) != nullptr) {
      output += buffer;
   }

   int status = pclose(fp);
   int exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;

   if (exit_code == 0) {
      return true;
   }

   // SSH failed - extract useful error info
   if (output.find("Permission denied") != std::string::npos) {
      error_msg = "SSH authentication failed (check SSH keys)";
   } else if (output.find("Connection refused") != std::string::npos) {
      error_msg = "SSH connection refused";
   } else if (output.find("Connection timed out") != std::string::npos) {
      error_msg = "SSH connection timed out";
   } else if (output.find("No route to host") != std::string::npos) {
      error_msg = "No route to host";
   } else if (!output.empty()) {
      // Truncate long error messages
      error_msg = output.substr(0, 100);
      if (output.length() > 100) error_msg += "...";
   } else {
      error_msg = "SSH test failed (exit code " + std::to_string(exit_code) + ")";
   }

   return false;
}

// Forward declarations
static void print_config_header(std::vector<std::string>& warnings);

// Print the "# spindle.conf generated by ..." banner followed by the header warnings and notes
// (one "# ..." line each).  Reading spindle.conf is not done here: gatherAllConfigInfo() in
// Spindle's own config code merges defaults, system and user spindle.conf, and the command line.
static void print_config_header(std::vector<std::string>& warnings)
{
   std::cout << "# spindle.conf generated by spindle-config-helper version "
             << PACKAGE_VERSION << std::endl;
   std::cout << "# Generated: " << get_timestamp() << std::endl;
   std::cout << "#" << std::endl;

   // Print each warning/note on its own line (already prefixed with # WARNING: or # Note:)
   for (const auto& warning : warnings) {
      std::cout << "# " << warning << std::endl;
   }

   if (!warnings.empty()) {
      std::cout << "#" << std::endl;
   }
}

static void print_path_variable(const std::string& name, const std::string& value,
                                 const std::vector<std::string>& comments)
{
   // Print comments above the variable
   for (const auto& comment : comments) {
      std::cout << "# " << comment << std::endl;
   }

   // If value is empty, comment out the line
   if (value.empty()) {
      std::cout << "# " << name << " =" << std::endl;
   } else {
      std::cout << name << " = " << value << std::endl;
   }
   // No blank line after - we put blank lines BEFORE sections instead
}

// Returns true if a configuration was produced, false if the helper had to report CRITICAL (no
// usable commpaths/cachepaths); main() turns that into a non-zero exit status.
static bool generate_default_config(const ConfigMap& confmap,
                                     const std::vector<MountPoint>& mounts,
                                     std::vector<std::string>& header_warnings,
                                     int mpi_rank, int mpi_size)
{
   // Determine best path for commpaths/cachepaths if using defaults
   std::string recommended_path;
   bool need_path_recommendation = false;

   // Check if commpaths or cachepaths are using the default $TMPDIR
   auto commpaths_result = confmap.getValueString(confCommPaths);
   auto cachepaths_result = confmap.getValueString(confCachePaths);

   bool commpaths_is_default = (commpaths_result.first && commpaths_result.second == "$TMPDIR");
   bool cachepaths_is_default = (cachepaths_result.first && cachepaths_result.second == "$TMPDIR");

   if (commpaths_is_default || cachepaths_is_default) {
      need_path_recommendation = true;
      std::vector<std::string> path_warnings;
      recommended_path = determine_best_path(mounts, path_warnings);

      // Add path-related warnings to header
      for (const auto& warning : path_warnings) {
         header_warnings.push_back(warning);
      }

      if (recommended_path.empty()) {
         header_warnings.push_back("CRITICAL: No suitable local filesystem found for commpaths/cachepaths");
         header_warnings.push_back("          Cannot generate valid configuration");
         // Print header with errors and exit
         print_config_header(header_warnings);
         return false;
      }
   }

   // SSH test results already collected in header_warnings (done in main before calling this function)

   // The root overlay rule (see apply_root_overlay_rule()) is an assumption; say so.
   for (const auto& mp : mounts) {
      if (mp.assumed_local)
         header_warnings.push_back("WARNING:  The root filesystem is an overlay whose lower layer is not visible; "
                                   "assuming it is node-local because its upper layer is on a local " +
                                   std::string("filesystem.  Edit the output if this node mounts its root over a network."));
   }

   // Header
   print_config_header(header_warnings);

   // Print one path setting.  For each entry of the configured list (plus, for python-prefix,
   // whatever discovery found) the stages are:
   //   1. analyze_path() each entry;
   //   2. sort entries into good and bad, by the warnings that count as critical;
   //   3. comment on every bad entry (NOTE for defaults and discovered paths, WARNING for the
   //      rest) and on every good entry that is kept with a doubt;
   //   4. fall back to the recommended TMPDIR-based path if nothing good is left (commpaths and
   //      cachepaths only);
   //   5. print the good entries, preceded by a comment describing their filesystem (one line if
   //      they share one, otherwise one line per filesystem naming its entries).
   // The value written is always only the good entries; the comments carry everything dropped.
   auto output_path_option = [&](SpindleConfigID config_id, const char* name,
                                  bool check_python = false) {
      // Check if this option is set (either default or user-specified)
      if (!confmap.isSet(config_id)) {
         return;
      }

      auto result = confmap.getValueString(config_id);
      if (!result.first || result.second.empty()) {
         return;
      }

      std::string paths = result.second;
      std::vector<std::string> comments;

      // If this is commpaths or cachepaths with $TMPDIR default, use recommended path
      if (need_path_recommendation &&
          (config_id == confCommPaths || config_id == confCachePaths) &&
          paths == "$TMPDIR" && !recommended_path.empty()) {
         paths = recommended_path;
      }

      // For python-prefix (Spindle parameter), discover additional Python installations
      std::vector<std::string> discovered_pythons;
      std::set<std::string> discovered_in_list;  // discovered paths we actually put in path_list
      PythonDiscoveryResult python_discovery;
      if (config_id == confPythonPrefix) {
         python_discovery = discover_python_paths();
         discovered_pythons = deduplicate_paths(python_discovery.paths);
      }

      // Analyze each path in the colon-separated list
      std::vector<std::string> path_list;
      std::vector<PathAnalysis> analyses;
      size_t pos = 0;
      int empty_elements = 0;
      while (pos < paths.length()) {
         size_t end = paths.find(':', pos);
         if (end == std::string::npos) {
            end = paths.length();
         }
         std::string path = paths.substr(pos, end - pos);
         if (!path.empty()) {
            path_list.push_back(path);
            analyses.push_back(analyze_path(path, mounts, check_python));
         } else {
            empty_elements++;
         }
         pos = end + 1;
      }
      // The loop above stops once it has passed the last ':', so a trailing ':' ("a:") ends the
      // list with an empty entry it never visited.
      if (!paths.empty() && paths.back() == ':')
         empty_elements++;
      // "a::b", ":a" and "a:" contain empty entries.  Spindle ignores them too (strtok_r()), so
      // dropping them is harmless, but nothing is dropped without a word.
      if (empty_elements > 0)
         comments.push_back("NOTE: Ignored " + std::to_string(empty_elements) + " empty "
                            + (empty_elements == 1 ? "entry" : "entries") + " in the list (Spindle ignores them too)");

      // Add discovered Python paths to the list
      if (config_id == confPythonPrefix) {
         // Add Python discovery warnings and notes first
         for (const auto& warning : python_discovery.warnings) {
            comments.push_back("WARNING: " + warning);
         }
         for (const auto& note : python_discovery.notes) {
            comments.push_back("NOTE: " + note);
         }
         // The same file can show up in more than one python's sys.path; say it once.
         std::set<std::string> skipped_seen;
         for (const auto& skipped : python_discovery.non_directories) {
            if (skipped_seen.insert(skipped).second)
               comments.push_back("NOTE: Skipped " + skipped + " from Python discovery: not a directory");
         }

         for (const auto& pypath : discovered_pythons) {
            // Check if not already in list
            bool already_present = false;
            for (const auto& existing : path_list) {
               PathAnalysis ex = analyze_path(existing, mounts, check_python);
               if (ex.resolved == resolve_real_path(pypath)) {
                  already_present = true;
                  break;
               }
            }
            if (!already_present) {
               path_list.push_back(pypath);
               analyses.push_back(analyze_path(pypath, mounts, check_python));
               discovered_in_list.insert(pypath);
               // The "Added ..." note is emitted after filtering (below), so that we never
               // claim to have added a path that the filter then drops.
            }
         }
      }

      std::set<std::string> user_names = check_python ? current_user_names() : std::set<std::string>();

      // Compiled-in default entries, to tell them from entries the user wrote.  (The merged value
      // cannot distinguish a user entry that equals a default; that counts as a default.)
      std::set<std::string> default_entries;
      {
         auto opt = getOptionsByID().find(config_id);
         if (opt != getOptionsByID().end() && opt->second.default_value)
            default_entries = split_path_list(opt->second.default_value);
      }
      std::vector<std::pair<std::string, std::string>> kept_doubts;   // user-written python entries kept despite doubts

      // Separate usable from unusable paths
      std::vector<std::string> good_paths, bad_paths;
      std::vector<std::string> bad_reasons;  // parallel to bad_paths

      for (size_t i = 0; i < path_list.size(); i++) {
         bool has_critical_issues = false;
         std::string reason;

         // sys.path entries that are not installation prefixes (module directories such as
         // /opt/nersc/pymon) have no bin/python*, and that is fine; see the comment on
         // PythonDiscoveryResult::module_paths.  Only the bin/python* test is waived for them.
         bool is_module_dir = check_python && python_discovery.module_paths.count(path_list[i]);

         // A path that cannot even be expanded is unusable whatever it is for.  We are told to be
         // run in the environment Spindle will run in, so a variable that is unset (or empty)
         // here is unset there too, and Spindle would fail on it; leave it out and say so.
         // Before this was checked, these warnings were not "critical", so e.g.
         // commpaths = "" or cachepaths = $UNSET went into the output unchanged and unremarked.
         for (const auto& warning : analyses[i].warnings) {
            if (warning == "Variable is not set" ||
                warning == "Variable expands to empty string" ||
                warning == "Cannot expand path" ||
                warning == "Path is empty" ||
                warning == "Path is not absolute" ||
                warning == "Path begins with '~', which Spindle does not expand") {
               has_critical_issues = true;
               reason = warning;
               break;
            }
         }

         // For python-prefix (Spindle parameter), check for Python installation issues
         if (has_critical_issues) {
            // already decided above
         } else if (check_python) {
            for (const auto& warning : analyses[i].warnings) {
               if (is_module_dir && warning.find("No bin/python") != std::string::npos)
                  continue;
               if (warning.find("No bin/python") != std::string::npos ||
                   warning.find("Path does not exist") != std::string::npos ||
                   warning.find("parent directory is not writable") != std::string::npos) {
                  has_critical_issues = true;
                  reason = warning;
                  break;
               }
            }
         } else {
            // For commpaths/cachepaths/localprefix
            for (const auto& warning : analyses[i].warnings) {
               if (warning.find("parent directory is not writable") != std::string::npos ||
                   warning == "Path exists but is not writable" ||
                   warning == "Cannot determine filesystem type" ||
                   warning.find("Cannot show the filesystem is node-local") != std::string::npos ||
                   warning.find("REMOTE filesystem") != std::string::npos) {
                  has_critical_issues = true;
                  reason = warning;
                  break;
               }
            }
         }

         // python-prefix heuristics (python_doubts()).  A discovered or default entry that fails
         // is left out.  An entry the user wrote is examined too, but KEPT, with a WARNING below.
         if (check_python && !has_critical_issues) {
            std::vector<std::string> doubts = python_doubts(analyses[i], user_names);
            if (!doubts.empty()) {
               std::string joined;
               for (const auto& d : doubts)
                  joined += (joined.empty() ? "" : "; and ") + d;
               std::string stripped = path_list[i];
               while (stripped.size() > 1 && stripped.back() == '/') stripped.pop_back();
               bool user_written = !discovered_in_list.count(path_list[i]) && !default_entries.count(stripped);
               if (user_written) {
                  kept_doubts.push_back(std::make_pair(path_list[i], joined));
               } else {
                  has_critical_issues = true;
                  reason = joined;
               }
            }
         }

         if (has_critical_issues) {
            bad_paths.push_back(path_list[i]);
            bad_reasons.push_back(reason);
         } else {
            good_paths.push_back(path_list[i]);
         }
      }

      for (const auto& kd : kept_doubts)
         comments.push_back("WARNING: Kept " + kd.first + ", but " + kd.second);

      // Report what discovery contributed, now that we know which paths survived.
      if (config_id == confPythonPrefix) {
         for (const auto& p : good_paths) {
            if (discovered_in_list.count(p))
               comments.push_back("NOTE: Added " + p + " from Python discovery");
         }
      }

      // Say what was left out, and why.  Nothing may simply vanish: before this was reported,
      // a remote commpaths entry or a nonexistent python-prefix entry disappeared with no
      // explanation.  How loudly we say it depends on who asked for the path:
      //   * found by Python discovery: a NOTE (the user never asked for it);
      //   * one of Spindle's compiled-in default entries: a NOTE (the user never asked for it
      //     either; e.g. the default python-prefix /usr/lib/python does not exist on most
      //     systems, and warning about that on every run would be noise);
      //   * anything else, i.e. spindle.conf or the command line: a WARNING, because something
      //     that was requested is missing from the output.
      // (The same defaults-versus-user distinction is made for local-prefix, below.)
      for (size_t i = 0; i < bad_paths.size(); i++) {
         // Compare without a trailing '/', as split_path_list does for the defaults.
         std::string stripped = bad_paths[i];
         while (stripped.size() > 1 && stripped.back() == '/') stripped.pop_back();
         if (discovered_in_list.count(bad_paths[i]))
            comments.push_back("NOTE: Skipped " + bad_paths[i] + " from Python discovery: " + bad_reasons[i]);
         else if (default_entries.count(stripped))
            comments.push_back("NOTE: Not including default entry " + bad_paths[i] + ": " + bad_reasons[i]);
         else
            comments.push_back("WARNING: Left out " + bad_paths[i] + ": " + bad_reasons[i]);
      }

      // If no good paths, add fallback
      if (good_paths.empty() && (config_id == confCommPaths || config_id == confCachePaths)) {
         if (!recommended_path.empty()) {
            good_paths.push_back(recommended_path);
            comments.push_back("NOTE: No usable paths found, using " + recommended_path);
         }
      }

      // Bad paths are dropped from the value, but each one was reported above.

      // A commpath containing a space fails at run time because of a bug in Spindle itself:
      // the pipe transport (src/client/client_comlib/client_api_pipe.c) joins the two fifo names,
      // which contain the commpath, into a space-separated string and reads them back with
      // sscanf("%ms %ms ..."), so the name is split at the space, the read returns 2 instead of 4,
      // the application crashes, and the front end exits 255 without a message.  cachepaths is not
      // affected.  The path is kept, not dropped: it is a correct path that will work once Spindle
      // is fixed, and dropping it would hide the problem rather than explain it.
      // A kept commpaths/cachepaths entry in (or under, if missing) a setgid directory fails the
      // same way, for both settings; see analyze_path().  Spindle skips a failing entry and goes
      // on to the next one, so it is only fatal when no other entry works.
      // A kept entry that does not exist yet is created by Spindle; say so.
      if (!check_python) {
         for (size_t i = 0; i < path_list.size(); i++) {
            if (std::find(good_paths.begin(), good_paths.end(), path_list[i]) == good_paths.end())
               continue;
            for (const auto& warning : analyses[i].warnings) {
               if (warning == "Directory has the setgid bit set")
                  comments.push_back("WARNING: Kept " + path_list[i] + ", but it is in a setgid directory, "
                                     "which makes Spindle fail at run time (a known Spindle bug, not a "
                                     "problem with this path).  Use a directory without the setgid bit");
               else if (warning == "Path does not exist (will be created by Spindle)")
                  comments.push_back("NOTE: " + path_list[i] + " does not exist; Spindle will create it");
            }
         }
      }

      if (config_id == confCommPaths) {
         for (const auto& p : good_paths) {
            if (p.find(' ') != std::string::npos)
               comments.push_back("WARNING: Kept " + p + ", but a space in a commpaths entry makes Spindle fail "
                                  "at run time (a known Spindle bug, not a problem with this path).  "
                                  "Use a path without a space");
         }
      }

      // Use only good paths in output
      if (!good_paths.empty()) {
         std::string filtered;
         for (const auto& p : good_paths) {
            if (!filtered.empty()) filtered += ":";
            filtered += p;
         }
         paths = filtered;
      } else {
         // No good paths at all - output commented line
         paths = "";
         if (check_python) {
            comments.push_back("WARNING: No valid Python installations found");
         }
      }

      // Describe the filesystem(s) the kept paths are on.
      //
      // Entries are grouped by the mount they are on.  When every kept entry is on the SAME
      // filesystem, one line covers the whole setting (this is the usual case, one $TMPDIR, and
      // its wording is unchanged from earlier versions):
      //     # commpaths: Local xfs filesystem, 900GB available
      // When the list spans several filesystems, each gets its own line naming the entries on it,
      // in the order the entries appear:
      //     # commpaths: /dev/shm/x: Local tmpfs filesystem, 251GB available
      //     # commpaths: /tmp, /var/tmp: Local xfs filesystem, 900GB available
      // (Before this, ONLY the first entry was described, and the line read as if it covered the
      // whole setting.  Nothing recorded why; it dated from the first version.)
      //
      // An entry whose filesystem is unknown has no line of its own: it already carries a
      // "Kept ..., but its filesystem type is unknown" warning.  python-prefix entries have no
      // mount lookup, so only a kernel-filesystem path can produce a line there.
      if (!good_paths.empty()) {
         struct FsGroup {
            const MountPoint *mount;     // set for a local filesystem
            bool kernel;                 // set for /proc, /sys, /dev
            std::vector<std::string> paths;
         };
         std::vector<FsGroup> groups;
         for (const auto& p : good_paths) {
            PathAnalysis a = analyze_path(p, mounts, check_python);
            const MountPoint *m = (a.mount && a.mount->is_local()) ? a.mount : nullptr;
            bool kernel = !m && is_kernel_filesystem(a.resolved);
            FsGroup *g = nullptr;
            for (auto& existing : groups) {
               if (existing.mount == m && existing.kernel == kernel) { g = &existing; break; }
            }
            if (!g) {
               groups.push_back(FsGroup{m, kernel, {}});
               g = &groups.back();
            }
            g->paths.push_back(p);
         }

         auto describe = [&](const FsGroup& g) {
            if (g.kernel)
               return std::string("Kernel filesystem");
            return "Local " + g.mount->fstype + " filesystem, " + std::to_string(g.mount->avail_gb) + "GB available";
         };

         if (groups.size() == 1) {
            if (groups[0].mount || groups[0].kernel)
               comments.push_back(std::string(name) + ": " + describe(groups[0]));
         } else {
            for (const auto& g : groups) {
               if (!g.mount && !g.kernel)
                  continue;              // unknown filesystem; already has its own warning
               std::string list;
               for (const auto& p : g.paths) {
                  if (!list.empty()) list += ", ";
                  list += p;
               }
               comments.push_back(std::string(name) + ": " + list + ": " + describe(g));
            }
         }
      }

      print_path_variable(name, paths, comments);
   };

   // Add comment block for commpaths and cachepaths
   std::cout << "#" << std::endl;
   std::cout << "# commpaths and cachepaths" << std::endl;
   std::cout << "# These two settings are colon-separated lists of local (on-node) storage that can be used for Spindle" << std::endl;
   std::cout << "#   sockets and caches, respectively.  If the entries below are commented out, they either pointed to" << std::endl;
   std::cout << "#   a non-local filesystem or were not writeable by this user.  Both of these are based on the" << std::endl;
   std::cout << "#   TMPDIR environment variable; fallback is /tmp." << std::endl;
   output_path_option(confCommPaths, "commpaths");
   output_path_option(confCachePaths, "cachepaths");

   // Add comment block for python-prefix
   std::cout << "#" << std::endl;
   std::cout << "# python-prefix" << std::endl;
   std::cout << "# This is a colon-separated list of paths that contain python packages (including site-specific" << std::endl;
   std::cout << "#   packages).  The directories will include PYTHONHOME (if specified) and the results of" << std::endl;
   std::cout << "#   checking python's sys.prefix and sys.path.  If the entry is commented out, the program could" << std::endl;
   std::cout << "#   not locate python libraries." << std::endl;

   output_path_option(confPythonPrefix, "python-prefix", true);

   // Special handling for localprefix - generate from top-level dirs without remote mounts
   auto localprefix_result = confmap.getValueString(confLocalPrefix);
   if (localprefix_result.first) {
      std::vector<std::string> generated_locals = generate_localprefix(mounts);
      std::vector<std::string> comments;

      // What we are given is the MERGED value: Spindle's compiled-in default list plus whatever
      // spindle.conf (system or user) added.  The two cannot be told apart by looking at the
      // merged string, so compare against the compiled-in default.
      //
      // Why this matters (bug seen on a NERSC system, Dec 2026): the code used to treat every entry
      // that generate_localprefix() had not produced as "user added".  The default "/var/" is
      // deliberately not generated when a remote filesystem is mounted under /var, and the
      // default "$TMPDIR" is never a top-level directory name, so both were reported as
      // "User-specified path has remote mounts underneath: /var" / "User added: $TMPDIR" even
      // though the user had specified neither, and /var/ was then written to the output anyway,
      // directly after the helper had said it was unsafe.
      std::set<std::string> configured_paths = split_path_list(localprefix_result.second);

      std::set<std::string> default_paths;
      {
         auto opt = getOptionsByID().find(confLocalPrefix);
         if (opt != getOptionsByID().end() && opt->second.default_value)
            default_paths = split_path_list(opt->second.default_value);
      }

      // Start from the generated list, which is already known to be free of remote mounts.
      std::set<std::string> all_paths;
      for (const auto& gpath : generated_locals) {
         all_paths.insert(gpath);
      }

      for (const auto& cpath : configured_paths) {
         if (std::find(generated_locals.begin(), generated_locals.end(), cpath) != generated_locals.end()) {
            continue;   // already included, and already validated
         }

         bool is_default = default_paths.count(cpath) > 0;

         // Check the real location: the entry may use a variable such as $TMPDIR, and the
         // mount table holds resolved paths.  If it cannot be expanded, check it as written.
         ExpandedPath ep = expand_path(cpath);
         std::string where = (ep.result == EXPAND_OK) ? resolve_real_path(ep.expanded) : cpath;
         const MountPoint *remote = find_remote_mount_under(where, mounts);

         if (remote && is_default) {
            // Not the user's doing, and unsafe: leave it out, and say so.
            comments.push_back("NOTE: Not including default entry " + cpath + "/: " +
                               nonlocal_phrase(*remote) + " is mounted at " + remote->path +
                               ", and local-prefix is for node-local directories");
            continue;
         }

         all_paths.insert(cpath);
         if (remote) {
            // The user asked for it explicitly, so keep it, but make the risk visible.
            comments.push_back("WARNING: User-specified path " + cpath + "/ is kept, but " +
                               nonlocal_phrase(*remote) + " is mounted at " + remote->path);
         } else if (!is_default) {
            comments.push_back("NOTE: User added: " + cpath);
         }
         // Default entries that are fine need no comment.
      }

      // Build output with trailing slashes
      std::string output_value;
      for (const auto& dir : all_paths) {
         if (!output_value.empty()) output_value += ":";
         output_value += (dir == "/" ? "/" : dir + "/");
      }

      // Add comment block for local-prefix
      std::cout << "#" << std::endl;
      std::cout << "# local-prefix" << std::endl;
      std::cout << "# This is a colon-separated list of paths that Spindle should treat as node-local filesystems" << std::endl;
      std::cout << "# (i.e., Spindle will not attempt to cache anything underneath these directories).  Only" << std::endl;
      std::cout << "# directories shown to be on node-local filesystems are listed." << std::endl;

      print_path_variable("local-prefix", output_value, comments);
   }
   return true;
}

static void print_version()
{
   std::cout << "spindle-config-helper version " << PACKAGE_VERSION << std::endl;
}

static void print_config_help()
{
   std::cout << "Spindle Configuration File Syntax\n";
   std::cout << "==================================\n\n";
   std::cout << "Config files use the format:  parameter_name = value\n";
   std::cout << "Lines starting with '#' are comments.\n";
   std::cout << "Single-letter command-line options (like -r) are NOT supported in config files.\n";
   std::cout << "Use the long form with hyphens as shown below.\n\n";
   std::cout << "Available configuration parameters:\n";
   std::cout << "-----------------------------------\n\n";

   // Initialize options list first
   initOptionsList();

   // Get options from Spindle's config system
   const std::map<std::string, const SpindleOption&> &opts = getOptionsByLongName();

   for (const auto& pair : opts) {
      const SpindleOption& opt = pair.second;

      // Skip command-line-only options (like confCmdlineOnly, confCmdlineNewgroup)
      if (opt.cmdline_long == nullptr || opt.cmdline_long[0] == '\0') {
         continue;
      }

      std::cout << opt.cmdline_long << " = ";

      // Show value format based on type
      switch (opt.conftype) {
         case cvBool:
            std::cout << "true/false";
            break;
         case cvInteger:
            std::cout << "<number>";
            break;
         case cvString:
         case cvStringOptional:
            std::cout << "<string>";
            break;
         case cvList:
            std::cout << "<path1>:<path2>:...";
            break;
         case cvEnum:
            if (!opt.enum_values.empty()) {
               bool first = true;
               for (const char* val : opt.enum_values) {
                  if (!first) std::cout << "/";
                  std::cout << val;
                  first = false;
               }
            }
            break;
      }

      if (opt.default_value && opt.default_value[0] != '\0') {
         std::cout << "  (default: " << opt.default_value << ")";
      }

      std::cout << "\n";

      if (opt.helptext && opt.helptext[0] != '\0') {
         std::cout << "    " << opt.helptext << "\n";
      }

      std::cout << "\n";
   }

   std::cout << "For more information, see: spindle --help\n";
}

static bool check_munge_available(bool in_sandbox)
{
   // Check if munge binary exists
   if (access("/usr/bin/munge", X_OK) != 0) {
      return false;
   }

   // If in sandbox, we can't test the daemon
   if (in_sandbox) {
      return true;  // Binary exists, can't test further
   }

   // Try to actually use munge to verify daemon is running
   pid_t pid = fork();
   if (pid == 0) {
      // Child: run munge -n with stdout/stderr redirected to /dev/null
      int devnull = open("/dev/null", O_WRONLY);
      dup2(devnull, STDOUT_FILENO);
      dup2(devnull, STDERR_FILENO);
      close(devnull);
      execl("/usr/bin/munge", "munge", "-n", (char*)NULL);
      _exit(127);
   } else if (pid > 0) {
      // Parent: wait for child
      int status;
      waitpid(pid, &status, 0);
      return WIFEXITED(status) && WEXITSTATUS(status) == 0;
   }

   return false;  // fork failed
}

static void print_usage(const char *progname)
{
   std::cout << "Usage: " << progname << " [OPTIONS]\n\n"
             << "Generate and validate Spindle configuration files for HPC environments.\n\n"
             << "INSTRUCTIONS:\n"
             << "  1) Set PYTHONHOME to the python your programs will use.\n"
             << "  2) Set TMPDIR to node-local temporary storage (e.g., /tmp).\n"
             << "  3) Run " << progname << " as you would any other parallel\n"
             << "     program, e.g., flux run -N2 -n2 " << progname << ".\n"
             << "  4) Check the output, then redirect/copypaste to\n"
             << "     ~/.spindle/spindle.conf\n\n"
             << "See the output for explanations of how spindle-config-helper chooses\n"
             << "  paths and validates the environment.  The spindle-config-helper(1) man\n"
             << "  page describes every case in detail, including known Spindle bugs.\n\n"
             << "OPTIONS:\n"
             << "  -h, --help              Display this help message and exit\n"
             << "  -V, --version           Display version information and exit\n"
             << "  --config-help           Display config file syntax for all Spindle options\n\n"
             << "SEE ALSO:\n"
             << "  spindle(1), spindle-config-helper(1)\n\n"
             << "VERSION:\n"
             << "  spindle-config-helper " << PACKAGE_VERSION << "\n"
             << std::endl;
}

// Detect if we're running under an MPI launcher by checking for MPI-related environment variables
static bool running_under_mpi()
{
   // Check for common MPI launcher environment variables
   const char* mpi_env_vars[] = {
      "PMI_RANK",           // PMI-based launchers
      "PMI_SIZE",
      "PMIX_RANK",          // PMIx
      "SLURM_PROCID",       // Slurm
      "SLURM_NTASKS",
      "FLUX_TASK_RANK",     // Flux
      "FLUX_JOB_SIZE",
      "OMPI_COMM_WORLD_RANK",  // OpenMPI
      "MPI_LOCALRANKID",    // Intel MPI
      nullptr
   };

   for (int i = 0; mpi_env_vars[i] != nullptr; i++) {
      if (getenv(mpi_env_vars[i]) != nullptr) {
         return true;
      }
   }

   return false;
}

int main(int argc, char *argv[])
{
   // Initialize MPI if running under an MPI launcher
   int mpi_rank = 0, mpi_size = 1;
   bool is_mpi_job = running_under_mpi();
   int mpi_initialized = 0;

   if (is_mpi_job) {
      MPI_Initialized(&mpi_initialized);

      if (!mpi_initialized) {
         MPI_Init(&argc, &argv);
      }
      MPI_Comm_rank(MPI_COMM_WORLD, &mpi_rank);
      MPI_Comm_size(MPI_COMM_WORLD, &mpi_size);
   }

   // Handle -h/--help, -V/--version, and --config-help
   for (int i = 1; i < argc; i++) {
      if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
         if (mpi_rank == 0) {
            print_usage(argv[0]);
         }
         if (is_mpi_job) {
            MPI_Finalize();
         }
         return 0;
      }
      if (strcmp(argv[i], "-V") == 0 || strcmp(argv[i], "--version") == 0) {
         if (mpi_rank == 0) {
            print_version();
         }
         if (is_mpi_job) {
            MPI_Finalize();
         }
         return 0;
      }
      if (strcmp(argv[i], "--config-help") == 0) {
         if (mpi_rank == 0) {
            print_config_help();
         }
         if (is_mpi_job) {
            MPI_Finalize();
         }
         return 0;
      }
      // Any other argument is an error (only -h/-V/--config-help allowed)
      if (argv[i][0] == '-') {
         if (mpi_rank == 0) {
            std::cerr << "Error: Unknown option '" << argv[i] << "'" << std::endl;
            std::cerr << "Try '" << argv[0] << " --help' for more information." << std::endl;
         }
         if (is_mpi_job) {
            MPI_Finalize();
         }
         return 1;
      }
   }

   // Build argv for gatherAllConfigInfo (needs dummy app)
   std::vector<char*> new_argv;
   new_argv.push_back(argv[0]);  // Program name

   // Add dummy app (required by Spindle's parser)
   char *dummy_sep = strdup("--");
   char *dummy_app = strdup("/bin/true");
   new_argv.push_back(dummy_sep);
   new_argv.push_back(dummy_app);

   char **modified_argv = new_argv.data();
   int modified_argc = new_argv.size();

   ConfigMap confmap;
   std::string errmsg;

   // Call Spindle's config parser to get defaults
   // Pass false for inExecutable since we're not the spindle launcher.  The final false stops it from
   // demanding a spindle.conf: this program exists to create one.
   if (!gatherAllConfigInfo(modified_argc, modified_argv, false, confmap, errmsg, false)) {
      std::cerr << "Error: " << errmsg << std::endl;
      free(dummy_app);
      free(dummy_sep);
      return 1;
   }

   // Clean up temporary argv
   free(dummy_app);
   free(dummy_sep);

   // Read the mount table.  Only rank 0 uses it (generate_default_config() runs there alone); the
   // other ranks parse it too, which is harmless but unnecessary.  The ssh test does not use it.
   std::vector<MountPoint> mounts = parse_mounts();

   // Collect header warnings
   std::vector<std::string> header_warnings;

   // Generate PYTHONHOME warning/note (only rank 0 needs to do this since it's the only one printing)
   // The detailed warnings/notes will be added per-path in the python-prefix section
   if (mpi_rank == 0) {
      const char* pythonhome_env = getenv("PYTHONHOME");
      if (!pythonhome_env || pythonhome_env[0] == '\0') {
         header_warnings.push_back("WARNING:  The PYTHONHOME environment variable was not set.");
      } else {
         // More detailed warnings/notes will appear in the python-prefix section
         // Just note that it was set here
         header_warnings.push_back("Note:  The PYTHONHOME environment variable is set.");
      }
   }

   // Generate Munge warning/note (only rank 0)
   if (mpi_rank == 0) {
      const char* sandbox_engine = getenv("SANDBOX_ENGINE");
      bool in_sandbox = (sandbox_engine != nullptr);

      if (check_munge_available(in_sandbox)) {
         header_warnings.push_back("Note:  Munge is working as expected.");
      } else {
         header_warnings.push_back("WARNING:  Munge is either not set up or not supported.");
      }
   }

   // ALL RANKS: Test SSH connectivity using ring topology (uses collective MPI operations)
   // MPI/SSH warning will be generated by test_ssh_ring or afterward
   if (!is_mpi_job) {
      // Not running under MPI
      if (mpi_rank == 0) {
         header_warnings.push_back("WARNING:  Not executing under MPI.  This environment may not match what is used by parallel programs.");
      }
   } else if (mpi_size > 1) {
      test_ssh_ring(mpi_rank, mpi_size, header_warnings);
   } else if (mpi_rank == 0) {
      // Single node - add single node warning
      header_warnings.push_back("WARNING:  Executing under MPI with a single compute node.  This may not give accurate ssh results.");
   }

   // Only rank 0 generates and prints output
   int exit_status = 0;
   if (mpi_rank == 0) {
      // Generate config to stdout.  Exit status 255 if it had to report CRITICAL (no usable
      // commpaths/cachepaths); every other outcome, warnings included, is 0.
      if (!generate_default_config(confmap, mounts, header_warnings, mpi_rank, mpi_size))
         exit_status = 255;
   }

   if (is_mpi_job) {
      MPI_Finalize();
   }
   return exit_status;
}
