Arquivos de dados da demo oficial gratuita do Euro Truck Simulator 2 1.40.4.8, byte a byte como o instalador oficial da SCS Software os traz. São da SCS Software; este projeto não é da SCS nem tem ligação com ela.

**Não é preciso baixar nada daqui à mão.** O app `ETS 2 Demo R` (o APK pequeno deste repositório) busca estes arquivos sozinho na primeira abertura, confere cada trecho pelo SHA-256 e continua de onde parou se a rede cair ou o app for fechado.

`base.scs` (6.143.823.061 bytes) vem em 6 trechos de até 1 GiB, porque o GitHub aceita no máximo 2 GiB por arquivo; o app junta os trechos.

```
ff025df14bf7c911742591023230ce4f548439c1b58cbdeffe8961f463ff0a23  base_cfg.scs  (12016 bytes)
a24b7a1048364535992e1a6687379caeed976a0afc43f5ebdace004e9e38588c  core.scs  (12940 bytes)
15ad4f1b00ca5ecb260d05677e4391cbe5c0690d8d320961b4d63f85e219aa5d  def.scs  (9248281 bytes)
c8203bc87a93cb9d634c843e3b8465e0b564d07fb31a174f1d5c27b229a79732  effect.scs  (18448870 bytes)
255917d3f697a23ce3c359b64bc08845ce53af564fe1083216a9aaf7e8c57225  locale.scs  (31708085 bytes)
29917f6572ba0d06bcc34ad6768cae6c21487f47962c30b5016c9f9fac4bb381  base.scs.piece000  (1073741824 bytes)
6e5fce474739f542de61fb5c8fa5fcb65a683d710c4a276aeaefced188417b18  base.scs.piece001  (1073741824 bytes)
85312b44d0fbf53e0621a73861f0f3378b0ef87e74752908ad6ce36a5a7769bd  base.scs.piece002  (1073741824 bytes)
d137e87712b8e504d6e377885744a94f357f8b0c27134b65adea9d7510ccaa2b  base.scs.piece003  (1073741824 bytes)
9b07d4a9e9241c24dae2ef413709ebffd2690fcc8323c1e76f3d59a2cbf0de4b  base.scs.piece004  (1073741824 bytes)
56d5ced06746228794be1de8202aa92ad6105921f4a22ae977d5e3d171ed1c46  base.scs.piece005  (775113941 bytes)
```
