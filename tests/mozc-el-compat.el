;;; mozc-el-compat.el --- Stock mozc.el against this helper  -*- lexical-binding: t -*-

;; Checks that Emacs' stock mozc.el (Mozc's own src/unix/emacs/mozc.el, unmodified) still works with
;; this helper: the greeting, conversion, commit, cancel and restarting the session.  The helper must
;; stay usable from mozc.el; extensions only act when a front end sends them.
;;
;; Run through tests\run-mozc-el-compat.ps1, which loads mozc.el first and sets:
;;   MOZC_EL_COMPAT_HELPER           the helper executable
;;   MOZC_EL_COMPAT_DEFAULT_PROFILE  the helper's default profile directory, which must stay untouched
;;
;; mozc.el's own settings are left at their defaults (the 1 s timeout included): a test that only passes
;; with other settings would not show that stock mozc.el works.  The helper always gets a fresh
;; --profile_dir, so the learning of the user's own Emacs is never read or written.

(require 'ert)
(require 'cl-lib)
(require 'mozc)

(defvar mozc-el-compat-helper (getenv "MOZC_EL_COMPAT_HELPER"))
(defvar mozc-el-compat-default-profile (getenv "MOZC_EL_COMPAT_DEFAULT_PROFILE"))

(defun mozc-el-compat--snapshot (dir)
  "Names, sizes and modification times of the files in DIR, or nil when DIR does not exist."
  (when (and dir (file-directory-p dir))
    (mapcar (lambda (f)
              (list (car f)
                    (file-attribute-size (cdr f))
                    (file-attribute-modification-time (cdr f))))
            (directory-files-and-attributes dir nil directory-files-no-dot-files-regexp))))

(defun mozc-el-compat--stop ()
  "Stop the helper as mozc.el does and wait for it to exit."
  (let ((proc mozc-helper-process))
    (mozc-helper-process-stop)
    (when proc
      (with-timeout (10 (error "The helper did not exit"))
        (while (process-live-p proc)
          (accept-process-output proc 0.1))))))

(defun mozc-el-compat--delete (dir)
  "Delete DIR, retrying while Windows still holds a file of the exited helper."
  (let ((tries 0))
    (while (and (file-exists-p dir)
                (condition-case err
                    (progn (delete-directory dir t) nil)
                  (file-error (if (< (cl-incf tries) 20) (progn (sleep-for 0.2) t) (signal (car err) (cdr err)))))))))

(defmacro mozc-el-compat-with-helper (&rest body)
  "Run BODY in a buffer shown in the selected window, with `mozc-mode' on and the helper
started on a fresh profile.  Stop the helper and check the default profile afterwards."
  (declare (indent 0))
  `(let* ((profile (make-temp-file "mozc-el-compat-" t))
          (mozc-helper-program-name mozc-el-compat-helper)
          (mozc-helper-program-args
           (list "--suppress_stderr"
                 (concat "--profile_dir=" (subst-char-in-string ?/ ?\\ (expand-file-name profile)))))
          (before (mozc-el-compat--snapshot mozc-el-compat-default-profile))
          (buffer (get-buffer-create "*mozc-el-compat*")))
     (unwind-protect
         (progn
           (switch-to-buffer buffer)
           (erase-buffer)
           (mozc-mode 1)
           (should mozc-mode)
           ,@body)
       (with-current-buffer buffer (mozc-mode -1))
       (mozc-el-compat--stop)
       (kill-buffer buffer)
       (mozc-el-compat--delete profile))
     (should (equal before (mozc-el-compat--snapshot mozc-el-compat-default-profile)))))

(defun mozc-el-compat-type (&rest keys)
  "Send KEYS to mozc.el one by one, as the command loop does.
A string stands for its characters, a symbol or a character for one event."
  (dolist (k keys)
    (dolist (event (if (stringp k) (string-to-list k) (list k)))
      (setq last-command-event event)
      (mozc-handle-event event))))

(defun mozc-el-compat-cancel ()
  "Press ESC until the preedit is gone (at most 3 times).  An ESC with nothing to cancel is not
sent: mozc.el would hand it back to Emacs, which waits for the rest of a key sequence."
  (let ((n 0))
    (while (and mozc-preedit-in-session-flag (< n 3))
      (mozc-el-compat-type 'escape)
      (cl-incf n))
    (should-not mozc-preedit-in-session-flag)))

(defun mozc-el-compat-text ()
  "The buffer text, which must hold no preedit any more."
  (should-not mozc-preedit-in-session-flag)
  (buffer-substring-no-properties (point-min) (point-max)))

(ert-deftest mozc-el-compat-greeting ()
  "mozc.el accepts the greeting and starts a session."
  (should (and mozc-el-compat-helper (file-executable-p mozc-el-compat-helper)))
  (mozc-el-compat-with-helper
    (should (process-live-p mozc-helper-process))
    (should (stringp mozc-helper-process-version))
    (should (eq (mozc-protobuf-get mozc-config-protobuf 'preedit-method) 'roman))))

(defun mozc-el-compat--convert (style)
  (let ((mozc-candidate-style style))
    (mozc-el-compat-with-helper
      (mozc-el-compat-type "kisha" ?\s 'return)
      (should (equal (mozc-el-compat-text) "記者"))
      ;; The next word goes after it.
      (mozc-el-compat-type "kisha" ?\s 'return)
      (should (equal (mozc-el-compat-text) "記者記者")))))

(ert-deftest mozc-el-compat-convert-echo-area ()
  "Space converts and RET commits the first candidate (candidates in the echo area)."
  (mozc-el-compat--convert 'echo-area))

(ert-deftest mozc-el-compat-convert-overlay ()
  "The same with mozc.el's default candidate style (an overlay at point)."
  (mozc-el-compat--convert 'overlay))

(ert-deftest mozc-el-compat-commit-hiragana ()
  "RET on a preedit commits it as typed."
  (mozc-el-compat-with-helper
    (mozc-el-compat-type "aiu" 'return)
    (should (equal (mozc-el-compat-text) "あいう"))))

(ert-deftest mozc-el-compat-backspace-and-escape ()
  "Backspace edits the preedit, ESC cancels it and leaves the buffer as it was."
  (mozc-el-compat-with-helper
    (mozc-el-compat-type "kana" ?\d 'return)
    (should (equal (mozc-el-compat-text) "か"))
    (mozc-el-compat-type "kisha" ?\s)
    (should mozc-preedit-in-session-flag)
    (mozc-el-compat-cancel)
    (should (equal (mozc-el-compat-text) "か"))
    (mozc-el-compat-type "ki" 'return)
    (should (equal (mozc-el-compat-text) "かき"))))

(ert-deftest mozc-el-compat-mode-off-and-on ()
  "Turning mozc-mode off and on again starts over with a working session."
  (mozc-el-compat-with-helper
    (mozc-el-compat-type "a" 'return)
    (mozc-mode -1)
    (should-not mozc-mode)
    (mozc-mode 1)
    (mozc-el-compat-type "kisha" ?\s 'return)
    (should (equal (mozc-el-compat-text) "あ記者"))))

(ert-deftest mozc-el-compat-settings-file ()
  "settings.json in the profile changes the idle Space from full-width to half-width, with no restart."
  (mozc-el-compat-with-helper
    (mozc-el-compat-type ?\s)
    (should (equal (mozc-el-compat-text) "　"))
    (with-temp-file (expand-file-name "settings.json" profile)
      (insert "{\"space_fullwidth\": false}"))
    (mozc-el-compat-type ?\s)
    (should (equal (mozc-el-compat-text) "　 "))))

;;; mozc-el-compat.el ends here
