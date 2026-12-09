# Contributing to HeadStart

Thanks for wanting to help. Bug reports, new game profiles and fixes are all welcome.

Before a pull request can be merged, you need to agree to the contributor agreement below.
You agree by adding this line to the description of your first pull request:

    I agree to the HeadStart Contributor Agreement, version 1.0.

Contributions are taken by pull request only. You agree once, and that covers every
contribution you make afterwards. Each contribution is under the version of the agreement
you last agreed to. When a new version is published, pull requests are merged only from
people who have agreed to it, by adding the same line with the new version number.

## Why there is an agreement

HeadStart's source is public, but all rights in it are reserved by itsloopyo (see LICENSE).
itsloopyo may later release HeadStart, in whole or in part, under an open source licence such as
MIT, and may use parts of it in other projects, such as cameraunlock-core. The agreement
gives itsloopyo the right to do all of that with your contribution too. You keep the copyright
in your work.

In return, itsloopyo promises that HeadStart stays free to download and use (section 4).

## HeadStart Contributor Agreement, version 1.0

"You" means the person agreeing to this, or the organisation they agree on behalf of.
"itsloopyo" means the person who holds the itsloopyo account on GitHub and publishes
HeadStart, and anyone they pass the HeadStart project on to. A "Contribution" is anything
you submit by pull request to the HeadStart repository that is meant to be part of
HeadStart: code, profiles, documentation, tests, images or anything else.

1. **You keep your copyright.** Nothing here transfers ownership of your Contribution to
   itsloopyo. You may use your own work in any way you like.

2. **Copyright licence.** You give itsloopyo a permanent, worldwide, free of charge,
   non-exclusive and irrevocable licence to use, copy, change, publish, distribute and
   sublicense your Contribution and works based on it, under any licence itsloopyo
   chooses, whether open source (such as MIT) or not. Anyone who receives your
   Contribution from itsloopyo receives it under the licence itsloopyo distributes it
   under. As far as the law allows, you waive, or agree not to assert, any moral rights
   in your Contribution against itsloopyo or anyone itsloopyo licenses it to.

3. **Patent licence.** If you hold a patent that your Contribution uses, you give
   itsloopyo, and anyone who receives software containing your Contribution, a permanent,
   worldwide, free of charge, non-exclusive and irrevocable licence to make, use, sell,
   offer for sale, import and otherwise transfer that software, as far as that patent
   would otherwise stop them. If you start a patent lawsuit claiming that HeadStart or
   your Contribution infringes a patent, the patent licences anyone gave you under this
   agreement end on the day you file it.

4. **HeadStart stays free.** For as long as itsloopyo publishes official builds of
   HeadStart, players will be able to download and use them free of charge. This does
   not stop itsloopyo from accepting donations, selling separate products or services,
   or charging others for permission to distribute, change or reuse HeadStart. A breach
   of this section does not end the licences in sections 2 and 3.

5. **What you confirm.** By agreeing, you confirm that:

   a. each Contribution is your own work, or you have the right to submit it under this
      agreement;

   b. if your employer or anyone else has rights in work you create, they have allowed
      you to contribute it under this agreement, or have waived those rights;

   c. where a Contribution includes or is based on someone else's work, you say so in the
      pull request, name the work and its licence, and that licence lets it be used as
      this agreement describes. Code under the GPL, LGPL or any other copyleft licence
      may not be submitted, because itsloopyo could not use it as section 2 describes;

   d. where a Contribution was written with the help of an AI tool, you say so in the
      pull request, and you have reviewed and stand behind what you submit;

   e. a Contribution contains no code, assets or data copied from a game. Facts found by
      studying a game, such as where a value is kept or what a class is called, are fine.

6. **Telling us about changes.** If you learn that anything you confirmed in section 5
   is no longer true, you will tell itsloopyo.

7. **No warranty.** Your Contribution is provided "as is". You do not have to support
   it, and you give no warranty for it, except what you confirmed in section 5.

8. **No obligation to use it.** itsloopyo does not have to accept, merge or ship any
   Contribution.

## Before you open a pull request

- A new source file starts with the same two lines as the others,
  `SPDX-License-Identifier: LicenseRef-Headstart` and `Copyright (c) 2026 itsloopyo`, in the
  file's comment style. A game profile carries no header. If you want your own name on
  a file you wrote or changed, add `Copyright (c) <year> <your name>` under itsloopyo's
  line.
- Keep each pull request to one change.
- Run `pixi run test` and check it passes.
