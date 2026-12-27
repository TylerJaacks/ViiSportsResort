<!--
  A screenshot from docs/public/screenshots/:
    <Screenshot name="golf-tee.png" caption="On the tee" />
-->
<script setup>
import { withBase } from 'vitepress'
defineProps({ name: { type: String, required: true }, caption: String })
</script>

<template>
  <figure class="shot">
    <img :src="withBase(`/screenshots/${name}`)" :alt="caption || name" />
    <figcaption v-if="caption">{{ caption }}</figcaption>
  </figure>
</template>
