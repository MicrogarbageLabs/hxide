/* dist.h -- `hxide dist`: the project's [package] sections, made into folders and archives to hand out.
 *
 * For each package: its targets are built (release, unless another config is asked for), and their
 * programs or libraries copied in and stripped (with the strip that goes with the target's compiler:
 * x86_64-w64-mingw32-strip for x86_64-w64-mingw32-gcc). Then its files and folders are copied in, under
 * the names given, the files that `crlf =` names get Windows line ends, and the folder is archived:
 *
 *   dist/packages/<folder>/          what's handed out, as it unpacks
 *   dist/packages/<folder>.tar.gz    ... or .zip (made with `zip`, or `bsdtar`)
 *
 * A package with no `targets =` gets the project's program if the project has no targets, else no
 * program at all (a package of files: sources, documents). Each run starts both from nothing. The project root must be the current directory. */
#ifndef HXIDE_DIST_H
#define HXIDE_DIST_H

#include "build.h"

/* only: one package's name, or NULL for all. Prints what it does. 0 ok, 1 something failed, 2 can't
   (no packages, no such package or target, a file that isn't there). */
int dist(const project *p, const build_opts *o, const char *only);

#endif
