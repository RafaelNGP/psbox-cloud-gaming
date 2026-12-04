@psbox_bug_reports path /v1/bug-reports
handle @psbox_bug_reports {
    request_body {
        max_size 1KB
    }
    reverse_proxy psbox-bug-reports:8080
}
