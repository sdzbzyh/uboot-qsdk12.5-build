/*
 * PA-220 flashing driver for the uBootKit upload pages (v28c).
 *
 * uBootKit's original flow is: upload -> "Update" / "Update & Reboot"
 * -> POST /result writes the image -> title "UPDATE COMPLETED" plus
 * either the result card (no reboot) or the spinner (reboot).  On the
 * PA-220 POST /result only ARMS a write plan; the image reaches flash
 * through the gated chunk loop (plan -> token -> apply -> per-chunk
 * read-back, whole-region CRC on the last chunk).  This file runs that
 * loop INSIDE the original upload card:
 *
 *   - title/hint: flashing.title.in_progress / flashing.hint.in_progress
 *   - progress:   the card's own #uploadProgress circle (#bar-circle,
 *                 --percent) and #progressStatus -- no extra panels,
 *                 nothing rendered outside #m
 *   - done:       flashing.title.done + flashing.hint.done (reboot,
 *                 spinner) or flashing.hint.continue + #resultSuccess
 *   - failure:    the card's #errorArea (fail.title.update)
 *
 * main.js stays the frozen uBootKit frontend: this file only wraps two
 * FileUploadComponent methods on the firmware/uboot pages.  The write
 * starts only from the user's Update click (never from a page load or
 * a poll), and the server re-checks the plan token on every chunk.
 * SPDX-License-Identifier: GPL-2.0+
 */
(function () {
    'use strict';

    if (typeof FileUploadComponent !== 'function')
        return;

    /* Per page: plan/apply endpoints and the byte count apply's
     * next_offset runs up to (eMMC: payload bytes; U-Boot: the whole
     * OCTEON image incl. header). */
    var KINDS = {
        firmware: {
            plan: '/mmc/plan',
            apply: '/mmc/apply',
            total: function (info) { return info.install.payload_size; }
        },
        uboot: {
            plan: '/uboot/plan',
            apply: '/uboot/apply',
            total: function (info) { return info.size; }
        }
    };
    var RETRIES = 3;

    var proto = FileUploadComponent.prototype;
    var origContinue = proto.continue;
    var origShowSuccess = proto.showSuccess;

    function kindOf(comp) {
        var page = comp && comp.options ? comp.options.pageName : '';
        return Object.prototype.hasOwnProperty.call(KINDS, page) ?
            KINDS[page] : null;
    }

    function mib(bytes) {
        return (bytes / 1048576).toFixed(2);
    }

    function setProgress(comp, done, total) {
        var els = comp.elements || {};
        var pct = total > 0 ?
            Math.max(0, Math.min(100, Math.floor(done * 100 / total))) : 0;

        if (els.progressCircle)
            els.progressCircle.style.setProperty('--percent', pct);
        if (els.progressStatus)
            els.progressStatus.textContent =
                mib(Math.min(done, total)) + ' / ' + mib(total) + ' MiB';
    }

    function fail(comp, info) {
        comp.showError('result', info && info.type ? info :
            { type: 'unknown', message: (info && info.message) || '' });
    }

    function finish(comp, reboot) {
        comp.setTitleAndHint('flashing.title.done',
            reboot ? 'flashing.hint.done' : 'flashing.hint.continue');
        /* Original uBootKit result presentation: spinner while the
         * device reboots, otherwise the result card with
         * flashing.msg.continue. */
        origShowSuccess.call(comp, 'result', { reboot: reboot });
    }

    function runApply(comp, kind) {
        var reboot = !!comp.pa220AutoReboot;

        comp.isUploading = true;
        comp.setTitleAndHint('flashing.title.in_progress',
                             'flashing.hint.in_progress');
        comp.showElementAndHideOthers('uploadProgress');
        setProgress(comp, 0, 0);

        fetch(kind.plan, { cache: 'no-store' }).then(function (r) {
            return r.json();
        }).then(function (plan) {
            var token, total, offset = 0, tries = 0;

            if (!plan || plan.status !== 'success' || !plan.info ||
                !plan.info.install || !plan.info.install.confirm) {
                fail(comp, plan && plan.info);
                return;
            }
            token = plan.info.install.confirm;
            total = kind.total(plan.info) || 0;
            setProgress(comp, 0, total);

            function retry(info) {
                if (++tries <= RETRIES) {
                    /* Same chunk again: apply is idempotent per offset
                     * and the server replays a completed plan. */
                    setTimeout(step, 1500);
                    return;
                }
                fail(comp, info);
            }

            function step() {
                var fd = new FormData();

                fd.append('confirm', token);
                fd.append('offset', '0x' + offset.toString(16));
                fetch(kind.apply, { method: 'POST', body: fd, cache: 'no-store' })
                    .then(function (r) { return r.json(); })
                    .then(function (a) {
                        var next;

                        tries = 0;
                        if (!a || a.status !== 'success' || !a.info) {
                            fail(comp, a && a.info);
                            return;
                        }
                        next = Number(a.info.next_offset) || 0;
                        setProgress(comp, next, total);
                        if (a.info.done) {
                            if (!a.info.verified) {
                                fail(comp, { type: 'verify_failed',
                                             message: 'read-back verification did not pass' });
                                return;
                            }
                            finish(comp, reboot);
                            return;
                        }
                        if (next <= offset) {
                            fail(comp, { type: 'unknown',
                                         message: 'apply made no progress at offset ' + offset });
                            return;
                        }
                        offset = next;
                        step();
                    }, function (e) {
                        retry({ type: 'http_error', message: String(e) });
                    });
            }
            step();
        }, function (e) {
            fail(comp, { type: 'http_error', message: String(e) });
        });
    }

    proto.continue = function (autoRebootAfterSuccess) {
        this.pa220AutoReboot = !!autoRebootAfterSuccess;
        return origContinue.apply(this, arguments);
    };

    proto.showSuccess = function (type, info) {
        var kind = kindOf(this);

        /* An armed install plan in the /result reply means "write
         * pending": run the chunk loop in the card, then show the
         * original done state. */
        if (type === 'result' && kind && info && info.install) {
            runApply(this, kind);
            return;
        }
        return origShowSuccess.apply(this, arguments);
    };
})();
