# App Store – what is left to do by hand

The app, texts and pictures are prepared. These steps need the developer's own
Apple account.

1. **Join the Apple Developer Program** (99 USD a year, in local currency):
   <https://developer.apple.com/programs/enroll/>. As an individual, the legal name
   is shown as the seller.
2. **App Store Connect → Business:** accept the Paid Apps Agreement, enter bank
   account and tax forms. Without it, purchases don't work, not even in the review.
3. **Business → Digital Services Act:** declare the trader status. With a paid
   version this is most likely “trader”; address, phone number and email are then
   shown on the App Store page in the EU.
4. **Small Business Program:** apply for it, Apple then keeps 15 % instead of 30 %:
   <https://developer.apple.com/app-store/small-business-program/>
5. **Register the bundle id** `net.moepi.moepc64` and create the app in App Store
   Connect. The id can't be changed later. Is the name “moepC64” still free?
6. **Copy the texts** from `STORE.md`, upload the pictures from `screenshots/`,
   create the two in-app purchases with exactly these product ids and add both to
   the version.
7. **Publish the pages:** `PRIVACY.md` and `SUPPORT.md` must be on GitHub (`main`)
   before the review; the app links to them.
8. **Build and upload:** `make appstore TEAM=<team id>`, then
   `open build/appstore/moepC64.xcarchive` and “Distribute App”. For another upload
   of the same version, raise `CURRENT_PROJECT_VERSION` first.
9. **TestFlight:** install it on the iPhone and play through trial, purchase and
   “Restore Purchase” once with Apple's sandbox (costs nothing).
10. **Submit for review.** Possible questions from Apple: the ROM files (answer in
    the review notes) and “C64” in the name.

The App Store version is an app of its own next to the one built from the source
code. Files and save games don't move over by themselves; copy them in the Files app
(“On My iPhone”), from one folder to the other.
