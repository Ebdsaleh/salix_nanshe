# NSH1 functional batch B01 fixtures

Model-free Windows checks for `nanshe-model-pipe --self-test-nsh1-functional`.

| Case | Oracle |
|---|---|
| FN-01 | Completed body `ok`; saturating 16 KiB body cap |
| FN-02 | Partial body plus incomplete marker |
| FN-03 | Cancelled prefix is not delivered |
| FN-04 | Engine throw and refuse stay errors; exception text is not leaked |
| FN-05 | After cancel, the next turn completes |
| FN-06 | After engine throw, the next turn completes |
| FN-07 | Two sequential turns keep distinct prompts and bodies |
| FN-08 | Grounded Partial keeps UTF-8 body, marker and verified footer within 16 KiB |
| FN-09 | Pipe deadline cooperatively cancels a held turn, then recovers |
| FN-10 | Named-pipe Response delivers the completed body |
| FN-11 | Named-pipe cancel is Error `Request could not be processed` with no prefix |
| FN-12 | Multi-turn pipe journey: complete, partial, cancel, recover |

These fixtures do not load a GGUF, claim ERIDU acceptance, or change NSH1 wire bytes.
